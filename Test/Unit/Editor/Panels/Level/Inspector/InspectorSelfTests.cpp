#include "pch.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Level/Inspector/InspectorPanel.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Unit/Editor/Shell/GUI/EditorSelfTestUtil.h"
#include "Unit/Editor/Shell/Input/EditorAutomationInputTestAccess.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( InspectorSelfTests )

    namespace
    {
        struct InspectorSelfTestsInternal
        {
            // ------------------------------------------------------------------------------
            // inspector.drawLeavesTheObjectAlone: 좁은 enum(CameraRole : uint8) 바로 뒤의 bool 을 인스펙터가 그리면서 건드리지 않는지 확인한다
            // ------------------------------------------------------------------------------
            struct InspectorTestState
            {
                static test::TestStep runInspectorDrawLeavesTheObjectAlone( test::TestStepContext& context )
                {
                    InspectorTestState& testState = context.getTestState<InspectorTestState>();
                    if ( context.getStepIndex() == 0 )
                    {
                        GameObjectManager* pManager = EditorSelfTestUtil::getActiveManager( context );
                        if ( pManager == nullptr )
                            return test::TestStep::Done;
                        GameObject* pObject = pManager->createGameObject( hashed_string( "EditorSelfTestCamera" ) );
                        if ( context.expect( pObject != nullptr, "could not create the probe object" ) == false )
                            return test::TestStep::Done;
                        CameraComponent* pCamera = pObject->addComponent<CameraComponent>();
                        if ( context.expect( pCamera != nullptr, "could not add a camera" ) == false )
                            return test::TestStep::Done;
                        pCamera->setRole( CameraRole::Custom );
                        pCamera->setOrthographic( true );
                        const expected<string> before = ObjectStateSerializer::save( pObject, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Snapshot } );
                        if ( context.expect( before.has_value(), "the probe object could not be saved" ) == false )
                            return test::TestStep::Done;
                        testState._objectID  = pObject->getObjectID();
                        testState._xmlBefore = *before;
                        (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<InspectorPanel>( true );
                        editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().selectGameObject( pObject );
                        return test::TestStep::WaitStable; // 정지는 같은 배치를 두 번 연속 본 뒤라 인스펙터가 적어도 두 번 그렸다
                    }

                    GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                    GameObject*        pObject  = ( pManager != nullptr ) ? pManager->findGameObjectByID( testState._objectID ) : nullptr;
                    if ( context.expect( pObject != nullptr, "the probe object disappeared" ) )
                    {
                        const CameraComponent* pCamera = pObject->getComponent<CameraComponent>();
                        (void)context.expect( pCamera != nullptr && pCamera->getRole() == CameraRole::Custom, "the inspector changed the camera role" );
                        (void)context.expect( pCamera != nullptr && pCamera->isOrthographic(), "the inspector cleared the bool next to the enum" );
                        const expected<string> after = ObjectStateSerializer::save( pObject, SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Snapshot } );
                        (void)context.expect( after.has_value() && *after == testState._xmlBefore, "drawing the inspector changed the object" );
                    }
                    const ImGuiWindow* pInspector = ImGui::FindWindowByName( EditorPanelTitles::makeWindowID( InspectorPanel::kPanelTitle ).c_str() );
                    (void)context.expect( pInspector != nullptr && pInspector->Hidden == false, "the inspector was not drawn" );
                    EditorSelfTestUtil::destroyProbeObject( testState._objectID );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
                string _xmlBefore;
            };

            // ------------------------------------------------------------------------------
            // inspector.resetToDefault: 값을 기본값에서 바꾸면 행의 "기본값과 다름" 이 켜지고, Reset to Default 한 번(되돌리기 한 단계)이면 값이 돌아가 꺼진다
            // ------------------------------------------------------------------------------
            struct ResetToDefaultTestState
            {
                /** @brief 되돌리기 요청은 게임 단계가 적용한다. 적용될 때까지 프레임마다 보는 최대 단계 수입니다. */
                static constexpr uint32 kMaxWaitSteps = 30;

                static test::TestStep runResetToDefaultClearsTheModifiedMark( test::TestStepContext& context )
                {
                    ResetToDefaultTestState& testState = context.getTestState<ResetToDefaultTestState>();
                    CommandStack&            stack = editor::EditorSubsystem::getSubsystem<CommandStack>();
                    if ( context.getStepIndex() == 0 )
                    {
                        GameObjectManager* pManager = EditorSelfTestUtil::getActiveManager( context );
                        if ( pManager == nullptr )
                            return test::TestStep::Done;
                        GameObject*      pObject = pManager->createGameObject( hashed_string( "EditorSelfTestResetToDefault" ) );
                        CameraComponent* pCamera = pObject != nullptr ? pObject->addComponent<CameraComponent>() : nullptr;
                        if ( context.expect( pCamera != nullptr, "could not create the probe camera" ) == false )
                            return test::TestStep::Done;
                        testState._objectID              = pObject->getObjectID();
                        testState._componentID           = pCamera->getComponentID();
                        const PropertyValueRow* pRow = testState.gatherRow();
                        if ( context.expect( pRow != nullptr, "the grid has no Orthographic row" ) == false )
                            return testState.finish();
                        (void)context.expect( pRow->_bModified == SW_FALSE, "a freshly added camera is marked as differing from its default" );

                        pCamera->setOrthographic( pCamera->isOrthographic() == false );
                        pRow = testState.gatherRow();
                        const bool bModifiedAndCanReset = pRow != nullptr && pRow->_bModified != SW_FALSE && pRow->_bCanReset != SW_FALSE;
                        if ( context.expect( bModifiedAndCanReset, "changing the value did not mark the row as differing from its default" ) == false )
                            return testState.finish();
                        testState._undoIndexBefore = stack.getCurrentIndex();
                        testState._model.resetToDefault( pRow->_rowID );
                        testState._model.endFrame();
                        testState._model.endTarget();
                        return test::TestStep::Continue;
                    }

                    GameObjectManager*     pManager = editor::EditorSceneUtil::getActiveObjectManager();
                    GameObject*            pObject  = pManager != nullptr ? pManager->findGameObjectByID( testState._objectID ) : nullptr;
                    const CameraComponent* pCamera  = pObject != nullptr ? pObject->getComponent<CameraComponent>() : nullptr;
                    if ( context.expect( pCamera != nullptr, "the probe camera disappeared" ) == false )
                        return testState.finish();
                    const bool bApplied = pCamera->isOrthographic() == false && stack.getCurrentIndex() != testState._undoIndexBefore;
                    if ( bApplied == false && context.getStepIndex() < kMaxWaitSteps )
                        return test::TestStep::Continue;
                    (void)context.expect( pCamera->isOrthographic() == false, "Reset to Default did not bring the value back" );
                    (void)context.expect( stack.getCurrentIndex() == testState._undoIndexBefore + 1, "Reset to Default did not leave exactly one undo step" );
                    const PropertyValueRow* pRow = testState.gatherRow();
                    (void)context.expect( pRow != nullptr && pRow->_bModified == SW_FALSE, "the row still differs from its default after Reset to Default" );
                    return testState.finish();
                }

            private:
                /** @brief 프로브 카메라를 그리드 모델에 묶어 값 행을 모으고 Orthographic 행을 돌려줍니다. 묶지 못했거나 행이 없으면 nullptr 입니다(묶음은 다음 모음까지 남는다). */
                const PropertyValueRow* gatherRow()
                {
                    _model.endTarget();
                    if ( _model.beginTarget( EditorPropertyGridTarget::makeSceneTarget( EditorPropertyGridScope::MainScene, _objectID, _componentID ) ) == false )
                        return nullptr;
                    PropertyGridGatherParams params{};
                    params._window._bSkipOffscreen = SW_FALSE;
                    _model.gather( params, _state );
                    const hashed_string propName( "_bOrthographic" );
                    for ( uint32 index = 0; index < _state._rowCount; ++index )
                    {
                        const PropertyValueRow& row = _state._listRow[index];
                        if ( row._depth == 0 && row._propName == propName )
                            return &row;
                    }
                    return nullptr;
                }

                /** @brief 모델을 풀고 프로브 오브젝트를 지웁니다. */
                test::TestStep finish()
                {
                    _model.endTarget();
                    EditorSelfTestUtil::destroyProbeObject( _objectID );
                    return test::TestStep::Done;
                }

            private:
                PropertyGridViewModel _model; // 인스펙터와 같은 편집 모델 — 표시 · 되돌리기가 같은 길이다
                PropertyGridViewState _state;
                uint64                _objectID{ 0 };
                uint64                _componentID{ 0 };
                size_t                _undoIndexBefore{ 0 };
            };

            // ------------------------------------------------------------------------------
            // inspector.unparentKeepsWorld: 돌리고 옮긴 부모 아래의 오브젝트를 Unparent 단추로 떼면 월드 자리가 그대로이고, 되돌리기 한 번이면 다시 붙는다
            // ------------------------------------------------------------------------------
            struct UnparentTestState
            {
                /** @brief 떼기 요청은 게임 단계가 적용한다. 적용될 때까지 프레임마다 보는 최대 수입니다. */
                static constexpr uint32 kMaxWaitSteps = 30;

                static test::TestStep runUnparentButtonKeepsWorld( test::TestStepContext& context )
                {
                    UnparentTestState& testState = context.getTestState<UnparentTestState>();
                    CommandStack&      stack     = editor::EditorSubsystem::getSubsystem<CommandStack>();
                    GameObjectManager* pManager  = EditorSelfTestUtil::getActiveManager( context );
                    if ( pManager == nullptr )
                        return test::TestStep::Done;
                    if ( testState._phase == 0 )
                        return testState.build( context, *pManager );

                    GameObject*           pParent    = pManager->findGameObjectByID( testState._parentID );
                    GameObject*           pChild     = pManager->findGameObjectByID( testState._childID );
                    const SceneComponent* pChildComp = pChild != nullptr ? pChild->getComponent<SceneComponent>() : nullptr;
                    if ( context.expect( pParent != nullptr && pChildComp != nullptr, "a probe object disappeared" ) == false )
                        return testState.finish();

                    if ( testState._phase == 1 )
                    {
                        const EditorSelfTestUtil::PressStep press = EditorSelfTestUtil::pressOnMark( context, "inspector.unparent", testState._hoverSteps );
                        if ( press == EditorSelfTestUtil::PressStep::Failed )
                            return testState.finish();
                        if ( press == EditorSelfTestUtil::PressStep::Pressed )
                            ++testState._phase;
                        return test::TestStep::Continue;
                    }
                    if ( testState._phase == 2 )
                    {
                        testState._undoIndexBefore = stack.getCurrentIndex();
                        EditorSelfTestUtil::releaseOnMark( "inspector.unparent" );
                        ++testState._phase;
                        return test::TestStep::Continue;
                    }
                    if ( pChild->getParent() != nullptr && ++testState._waitSteps < kMaxWaitSteps )
                        return test::TestStep::Continue;

                    (void)context.expect( pChild->getParent() == nullptr, "the Unparent button did not detach the child" );
                    (void)context.expect( testState.isAtProbePoint( *pChildComp ), "unparenting moved the child in the world" );
                    (void)context.expect( stack.getCurrentIndex() == testState._undoIndexBefore + 1, "unparenting did not leave exactly one undo step" );
                    stack.undo();
                    pChild     = pManager->findGameObjectByID( testState._childID );
                    pChildComp = pChild != nullptr ? pChild->getComponent<SceneComponent>() : nullptr;
                    (void)context.expect( pChild != nullptr && pChild->getParent() == pParent, "one undo did not attach the child again" );
                    (void)context.expect( pChildComp != nullptr && testState.isAtProbePoint( *pChildComp ), "undo moved the child in the world" );
                    return testState.finish();
                }

            private:
                /** @brief 돌리고 옮긴 부모와 그 아래 자식을 세우고 자식을 골라 인스펙터를 띄웁니다. */
                test::TestStep build( test::TestStepContext& context, GameObjectManager& manager )
                {
                    GameObject*     pParent     = manager.createGameObject( hashed_string( "EditorSelfTestUnparentParent" ) );
                    GameObject*     pChild      = manager.createGameObject( hashed_string( "EditorSelfTestUnparentChild" ) );
                    SceneComponent* pParentComp = pParent != nullptr ? pParent->addComponent<SceneComponent>() : nullptr;
                    SceneComponent* pChildComp  = pChild != nullptr ? pChild->addComponent<SceneComponent>() : nullptr;
                    const bool      bAttached   = pParentComp != nullptr && pChildComp != nullptr && pChildComp->attachToComponent( pParentComp );
                    if ( context.expect( bAttached, "could not attach the probe child" ) == false )
                        return test::TestStep::Done;
                    pParentComp->setLocalPosition( float3{ 4.0f, 1.0f, -2.0f } );
                    pParentComp->setLocalRotation( float3{ 0.0f, 1.2f, 0.0f } );
                    pChildComp->setLocalPosition( float3{ 2.0f, 0.5f, 0.0f } );
                    pChildComp->setLocalRotation( float3{ 0.3f, 0.0f, 0.0f } );
                    _parentID   = pParent->getObjectID();
                    _childID    = pChild->getObjectID();
                    _probePoint = float3::transform( kLocalProbe, pChildComp->getWorldMatrix() );
                    _phase      = 1;

                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen<InspectorPanel>( true );
                    editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().selectGameObject( pChild );
                    return test::TestStep::WaitStable; // 인스펙터가 단추를 그려 레이블이 생긴 뒤에 누른다
                }

                /** @brief 자식의 로컬 점 `kLocalProbe` 가 떼기 전의 월드 자리에 있으면 true 입니다(위치 · 회전 · 크기를 함께 본다). */
                bool isAtProbePoint( const SceneComponent& component ) const
                {
                    return float3::transform( kLocalProbe, component.getWorldMatrix() ).isNearlyEqual( _probePoint, 1e-3f );
                }

                /** @brief 되돌리기 기록을 비우고 프로브 오브젝트를 지웁니다(부모를 지우면 붙은 자식도 지워진다). */
                test::TestStep finish()
                {
                    editor::EditorSubsystem::getSubsystem<CommandStack>().clear();
                    EditorSelfTestUtil::destroyProbeObject( _childID );
                    EditorSelfTestUtil::destroyProbeObject( _parentID );
                    sw::editor::EditorAutomationInputTestAccess::moveMouseAway();
                    return test::TestStep::Done;
                }

            private:
                static inline const float3 kLocalProbe{ 1.0f, 1.0f, 1.0f };

                float3 _probePoint{};
                uint64 _parentID{ 0 };
                uint64 _childID{ 0 };
                size_t _undoIndexBefore{ 0 };
                uint32 _phase{ 0 };
                uint32 _hoverSteps{ 0 };
                uint32 _waitSteps{ 0 };
            };
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( InspectorSelfTests )

    SW_EDITOR_SELF_TEST( inspector, drawLeavesTheObjectAlone, &InspectorSelfTestsInternal::InspectorTestState::runInspectorDrawLeavesTheObjectAlone )
    SW_EDITOR_SELF_TEST( inspector, resetToDefault, &InspectorSelfTestsInternal::ResetToDefaultTestState::runResetToDefaultClearsTheModifiedMark )
    SW_EDITOR_SELF_TEST( inspector, unparentKeepsWorld, &InspectorSelfTestsInternal::UnparentTestState::runUnparentButtonKeepsWorld )

    SW_TEST_FILE_END()
} // namespace sw::editor
