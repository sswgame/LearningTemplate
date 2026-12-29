#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/EditorSelfTestCase.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"

// 씬 편집 명령을 되돌리면 명령이 건드린 다른 오브젝트까지 돌아오는지 확인한다.
namespace sw::editor
{
    SW_TEST_FILE_BEGIN( EditorSceneCommandsSelfTests )

    namespace
    {
        struct EditorSceneCommandsSelfTestsInternal
        {
            /**
             * @brief 다른 오브젝트가 붙은 씬 컴포넌트를 지웠다 되돌리면 그 오브젝트가 다시 붙는지 봅니다.
             * @details 부착은 자식 쪽 상태라 부모의 단계만 적으면 컴포넌트는 돌아와도 자식이 루트에 남는다.
             */
            static test::TestStep runRemovedComponentKeepsChildAttachment( test::TestStepContext& context )
            {
                Scene* const pScene = editor::EditorSubsystem::getSubsystem<SceneSubsystem>().getActiveScene();
                if ( context.expect( pScene != nullptr && pScene->getObjectManager() != nullptr, "there is no active scene to edit" ) == false )
                    return test::TestStep::Done;
                GameObjectManager&    manager     = *pScene->getObjectManager();
                GameObject* const     pParent     = manager.createGameObject( hashed_string( "UndoAttachParentProbe" ) );
                GameObject* const     pChild      = manager.createGameObject( hashed_string( "UndoAttachChildProbe" ) );
                SceneComponent* const pParentComp = pParent->addComponent<SceneComponent>();
                SceneComponent* const pChildComp  = pChild->addComponent<SceneComponent>();
                (void)context.expect( pChildComp->attachToComponent( pParentComp ) && pChild->getParent() == pParent, "the probe child could not be attached" );

                {
                    EditorTransaction transaction;
                    (void)context.expect( EditorSceneCommands::destroyComponent( transaction, &manager, pParent, pParentComp ), "the parent component could not be removed" );
                }
                manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
                (void)context.expect( pChild->getParent() == nullptr, "the child kept a parent whose component is gone" );

                CommandStack& stack = editor::EditorSubsystem::getSubsystem<CommandStack>();
                stack.undo();
                (void)context.expect( pParent->getComponent<SceneComponent>() != nullptr, "undo did not bring the component back" );
                (void)context.expect( pChild->getParent() == pParent, "undo did not attach the child again" );

                stack.clear();
                manager.destroyGameObject( pParent ); // 붙은 자식도 함께 지운다
                return test::TestStep::Done;
            }
        };
    } // namespace

    SW_EDITOR_SELF_TEST( sceneCommands, removedComponentKeepsChildAttachment, &EditorSceneCommandsSelfTestsInternal::runRemovedComponentKeepsChildAttachment )

    SW_TEST_FILE_END()
} // namespace sw::editor
