#include "pch.h"

#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Level/MapCheck/MapCheckPanel.h"
#include "Editor/Panels/Level/MapCheck/Model/MapCheckViewModel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectValidation.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Unit/Editor/Panels/Level/MapCheck/MapCheckPanelTestAccess.h"

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( MapCheckSelfTests )

    namespace
    {
        struct MapCheckSelfTestsInternal
        {
            // ------------------------------------------------------------------------------
            // mapCheck.selectsIssueObject: 결과 행을 누르면 그 오브젝트가 선택된다. 검증 결과는 SceneValidationIssuesSubsystem 의 표에 replaceIssues 로 넣는다
            // ------------------------------------------------------------------------------
            struct MapCheckTestState
            {
                static test::TestStep runMapCheckSelectsIssueObject( test::TestStepContext& context )
                {
                    constexpr const utf8* kObjectName = "MapCheckSelfTestObject";

                    GameObjectManager* pManager  = editor::EditorSceneUtil::getActiveObjectManager();
                    MapCheckTestState& testState     = context.getTestState<MapCheckTestState>();
                    const uint32       stepIndex = context.getStepIndex();
                    if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                        return test::TestStep::Done;
                    MapCheckPanel* pPanel = editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().findPanel<MapCheckPanel>();
                    if ( context.expect( pPanel != nullptr, "no map check panel" ) == false )
                        return test::TestStep::Done;

                    if ( stepIndex == 0 )
                    {
                        GameObject* pObject = pManager->createGameObject( hashed_string( kObjectName ) );
                        if ( context.expect( pObject != nullptr, "could not create the self test object" ) == false )
                            return test::TestStep::Done;
                        testState._objectID = pObject->getObjectID();
                        ValidationIssue issue{};
                        issue._message     = "self test issue";
                        issue._sourceLabel = kObjectName;
                        issue._typeName    = hashed_string( "sw::PointLightComponent" );
                        issue._severity    = LogLevel::Error;
                        pManager->getSubsystem<SceneValidationIssuesSubsystem>().replaceIssues( testState._objectID, { issue } );
                        editor::EditorFocusUtil::getMainSceneSelection().clearObjectSelection();
                        (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( MapCheckPanel::kPanelID, true );
                        editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>().requestOpenPanelByID( MapCheckPanel::kPanelID );
                        return test::TestStep::WaitStable; // 패널이 열리고 줄을 다시 만든다
                    }

                    // 오류가 먼저 나오고 이 테스트의 결과는 오류 하나다. 첫 오류 행들 중에서 이 오브젝트의 행을 누른다.
                    bool bSelected = false;
                    for ( uint32 rowIndex = 0; rowIndex < sw::editor::MapCheckPanelTestAccess::getRowCount( *pPanel ) && bSelected == false; ++rowIndex )
                    {
                        if ( sw::editor::MapCheckPanelTestAccess::selectRowObject( *pPanel, rowIndex ) == false )
                            continue;
                        const GameObject* pPrimary = editor::EditorFocusUtil::getMainSceneSelection().getPrimaryObject();
                        bSelected                  = pPrimary != nullptr && pPrimary->getObjectID() == testState._objectID;
                    }
                    (void)context.expect( bSelected, "clicking the issue row did not select its object" );

                    pManager->getSubsystem<SceneValidationIssuesSubsystem>().removeSource( testState._objectID );
                    editor::EditorFocusUtil::getMainSceneSelection().clearObjectSelection();
                    GameObject* pObject = pManager->findGameObjectByID( testState._objectID );
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                    (void)editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( MapCheckPanel::kPanelID, false );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };

            // ------------------------------------------------------------------------------
            // mapCheck.fixTargetsItsComponent: 같은 타입 컴포넌트가 둘인 오브젝트에서 둘째가 낸 결과의 고침은 둘째에 써진다(타입 이름으로 첫째를 고르던 결함)
            // ------------------------------------------------------------------------------
            struct MapCheckFixTestState
            {
                static test::TestStep runMapCheckFixTargetsItsComponent( test::TestStepContext& context )
                {
                    constexpr float32     kFixedRadius = 7.0f;
                    GameObjectManager*    pManager     = editor::EditorSceneUtil::getActiveObjectManager();
                    MapCheckFixTestState& testState        = context.getTestState<MapCheckFixTestState>();
                    if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                        return test::TestStep::Done;

                    if ( context.getStepIndex() == 0 )
                    {
                        GameObject* pObject = pManager->createGameObject( hashed_string( "MapCheckFixSelfTestObject" ) );
                        if ( context.expect( pObject != nullptr, "could not create the self test object" ) == false )
                            return test::TestStep::Done;
                        testState._objectID              = pObject->getObjectID();
                        PointLightComponent* pFirst  = pObject->addComponent<PointLightComponent>();
                        PointLightComponent* pSecond = pObject->addComponent<PointLightComponent>();
                        const bool           bBoth   = pFirst != nullptr && pSecond != nullptr && pFirst->getCachedTypeInfo() != nullptr;
                        if ( context.expect( bBoth, "could not add two point lights" ) == false )
                        {
                            pManager->destroyGameObject( pObject );
                            return test::TestStep::Done;
                        }
                        testState._firstID     = pFirst->getComponentID();
                        testState._secondID    = pSecond->getComponentID();
                        testState._firstRadius = pFirst->getRadius();
                        ValidationIssue issue{};
                        issue._message           = "self test fix";
                        issue._typeName          = pFirst->getCachedTypeInfo()->_fullyQualifiedName;
                        issue._sourceID          = testState._objectID;
                        issue._componentID       = testState._secondID;
                        issue._fix._propertyName = hashed_string( "_radius" );
                        issue._fix._valueText    = "7";
                        issue._fix._description  = "Set Radius to 7 m";
                        MapCheckViewModel::requestFix( issue );
                        return test::TestStep::WaitStable; // 게임 단계가 요청을 실행한다
                    }

                    GameObject* pObject = pManager->findGameObjectByID( testState._objectID );
                    if ( context.expect( pObject != nullptr, "the self test object is gone" ) == false )
                        return test::TestStep::Done;
                    const PointLightComponent* pFirst  = static_cast<const PointLightComponent*>( pObject->findComponentByID( testState._firstID ) );
                    const PointLightComponent* pSecond = static_cast<const PointLightComponent*>( pObject->findComponentByID( testState._secondID ) );
                    if ( context.expect( pFirst != nullptr && pSecond != nullptr, "a point light is gone" ) )
                    {
                        (void)context.expect( pSecond->getRadius() == kFixedRadius, "the second light did not get the fix" );
                        (void)context.expect( pFirst->getRadius() == testState._firstRadius, "the fix went to the first light of the same type" );
                        CommandStack* pStack = editor::EditorSubsystem::findSubsystem<CommandStack>();
                        if ( pStack != nullptr )
                            (void)pStack->undo(); // 고침 단계를 남기지 않는다 — 뒤 테스트가 되돌리기 수를 본다
                    }
                    pManager->getSubsystem<SceneValidationIssuesSubsystem>().removeSource( testState._objectID );
                    pObject = pManager->findGameObjectByID( testState._objectID );
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                    return test::TestStep::Done;
                }

            private:
                uint64  _objectID{ 0 };
                uint64  _firstID{ 0 };
                uint64  _secondID{ 0 };
                float32 _firstRadius{ 0.0f };
            };
        };
    } // namespace

    SW_TEST_FILE_END()

    SW_TEST_FILE_BEGIN( MapCheckSelfTests )

    SW_EDITOR_SELF_TEST( mapCheck, selectsIssueObject, &MapCheckSelfTestsInternal::MapCheckTestState::runMapCheckSelectsIssueObject )
    SW_EDITOR_SELF_TEST( mapCheck, fixTargetsItsComponent, &MapCheckSelfTestsInternal::MapCheckFixTestState::runMapCheckFixTargetsItsComponent )

    SW_TEST_FILE_END()
} // namespace sw::editor
