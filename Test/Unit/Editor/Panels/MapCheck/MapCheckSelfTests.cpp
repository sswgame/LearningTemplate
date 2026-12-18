#include "pch.h"

#include "Dev/Engine/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"

#include "Editor/Common/EditorSelfTestCase.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/MapCheck/MapCheckPanel.h"
#include "Editor/Panels/MapCheck/Model/MapCheckViewModel.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Serialization/ObjectValidation.h"
#include "Engine/Visual/Component/PointLightComponent.h"

#include "Foundation/Reflection/TypeInfo.h"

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

                    GameObjectManager* pManager  = editor::getActiveObjectManager();
                    MapCheckTestState& probe     = context.getTestState<MapCheckTestState>();
                    const uint32       stepIndex = context.getStepIndex();
                    if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                        return test::TestStep::Done;
                    MapCheckPanel* pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanel<MapCheckPanel>();
                    if ( context.expect( pPanel != nullptr, "no map check panel" ) == false )
                        return test::TestStep::Done;

                    if ( stepIndex == 0 )
                    {
                        GameObject* pObject = pManager->createGameObject( hashed_string( kObjectName ) );
                        if ( context.expect( pObject != nullptr, "could not create the self test object" ) == false )
                            return test::TestStep::Done;
                        probe._objectID = pObject->getObjectID();
                        ValidationIssue issue{};
                        issue._message     = "self test issue";
                        issue._sourceLabel = kObjectName;
                        issue._typeName    = hashed_string( "sw::PointLightComponent" );
                        issue._severity    = LogLevel::Error;
                        pManager->getSubsystem<SceneValidationIssuesSubsystem>().getLog().replaceIssues( probe._objectID, { issue } );
                        editor::getMainSceneSelection().clearObjectSelection();
                        (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( MapCheckPanel::kPanelID, true );
                        editor::getSubsystem<EditorWorkspaceSubsystem>().requestOpenPanelByID( MapCheckPanel::kPanelID );
                        return test::TestStep::WaitStable; // 패널이 열리고 줄을 다시 만든다
                    }

                    // 오류가 먼저 나오고 이 테스트의 결과는 오류 하나다. 첫 오류 행들 중에서 이 오브젝트의 행을 누른다.
                    bool bSelected = false;
                    for ( uint32 rowIndex = 0; rowIndex < pPanel->getRowCount() && bSelected == false; ++rowIndex )
                    {
                        if ( pPanel->selectRowObject( rowIndex ) == false )
                            continue;
                        const GameObject* pPrimary = editor::getMainSceneSelection().getPrimaryObject();
                        bSelected                  = pPrimary != nullptr && pPrimary->getObjectID() == probe._objectID;
                    }
                    (void)context.expect( bSelected, "clicking the issue row did not select its object" );

                    pManager->getSubsystem<SceneValidationIssuesSubsystem>().getLog().removeSource( probe._objectID );
                    editor::getMainSceneSelection().clearObjectSelection();
                    GameObject* pObject = pManager->findGameObjectByID( probe._objectID );
                    if ( pObject != nullptr )
                        pManager->destroyGameObject( pObject );
                    (void)editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( MapCheckPanel::kPanelID, false );
                    return test::TestStep::Done;
                }

            private:
                uint64 _objectID{ 0 };
            };

            // ------------------------------------------------------------------------------
            // mapCheck.fixTargetsItsComponent: 같은 타입 컴포넌트가 둘인 오브젝트에서 둘째가 낸 결과의 고침은 둘째에 써진다(타입 이름으로 첫째를 고르던 결함)
            // ------------------------------------------------------------------------------
            static test::TestStep runMapCheckFixTargetsItsComponent( test::TestStepContext& context )
            {
                constexpr float32  kFixedRadius = 7.0f;
                GameObjectManager* pManager     = editor::getActiveObjectManager();
                if ( context.expect( pManager != nullptr, "no active scene" ) == false )
                    return test::TestStep::Done;
                GameObject* pObject = pManager->createGameObject( hashed_string( "MapCheckFixSelfTestObject" ) );
                if ( context.expect( pObject != nullptr, "could not create the self test object" ) == false )
                    return test::TestStep::Done;
                PointLightComponent* pFirst  = pObject->addComponent<PointLightComponent>();
                PointLightComponent* pSecond = pObject->addComponent<PointLightComponent>();
                const bool           bBoth   = pFirst != nullptr && pSecond != nullptr && pFirst->findCachedTypeInfo() != nullptr;
                if ( context.expect( bBoth, "could not add two point lights" ) )
                {
                    const float32   firstRadius = pFirst->getRadius();
                    ValidationIssue issue{};
                    issue._message                = "self test fix";
                    issue._typeName               = pFirst->findCachedTypeInfo()->_fullyQualifiedName;
                    issue._sourceID               = pObject->getObjectID();
                    issue._componentID            = pSecond->getComponentID();
                    issue._fix._propertyName      = hashed_string( "_radius" );
                    issue._fix._valueText         = "7";
                    issue._fix._description       = "Set Radius to 7 m";
                    MapCheckViewModel model;
                    (void)context.expect( model.applyFix( issue ) == 1, "the fix was not applied" );
                    (void)context.expect( pSecond->getRadius() == kFixedRadius, "the second light did not get the fix" );
                    (void)context.expect( pFirst->getRadius() == firstRadius, "the fix went to the first light of the same type" );
                    CommandStack* pStack = editor::findSubsystem<CommandStack>();
                    if ( pStack != nullptr )
                        (void)pStack->undo(); // 고침 단계를 남기지 않는다 — 뒤 테스트가 되돌리기 수를 본다
                }
                pManager->getSubsystem<SceneValidationIssuesSubsystem>().getLog().removeSource( pObject->getObjectID() );
                pManager->destroyGameObject( pObject );
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_TEST_FILE_END()
} // namespace sw::editor

namespace sw::editor
{
    SW_TEST_FILE_BEGIN( MapCheckSelfTests )

    SW_EDITOR_SELF_TEST( mapCheck, selectsIssueObject, &MapCheckSelfTestsInternal::MapCheckTestState::runMapCheckSelectsIssueObject )
    SW_EDITOR_SELF_TEST( mapCheck, fixTargetsItsComponent, &MapCheckSelfTestsInternal::runMapCheckFixTargetsItsComponent )

    SW_TEST_FILE_END()
} // namespace sw::editor
