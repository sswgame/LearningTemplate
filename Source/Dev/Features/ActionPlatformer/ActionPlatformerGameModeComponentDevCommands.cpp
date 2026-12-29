/**
 * @file ActionPlatformerGameModeComponentDevCommands.cpp
 * @brief `ActionPlatformerGameModeComponent` 의 개발 명령입니다. 감시 값은 컴포넌트의 `FUNCTION( Watch )` 다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"

namespace sw
{
    namespace
    {
        struct ActionPlatformerGameModeComponentDevCommandsInternal
        {
            static DevCommandResult runKill( const vector<string>& /*listArgument*/ )
            {
                GameObjectManager* const                 pManager  = engine::ActiveSceneUtil::findActiveObjectManager();
                ActionPlatformerGameModeComponent* const pGameMode = pManager != nullptr ? pManager->getComponentRegistry().findUnique<ActionPlatformerGameModeComponent>() : nullptr;
                if ( pGameMode == nullptr )
                    return DevCommandFailure::make( "actionplatformer.kill: no single action platformer game mode in the active scene" );
                if ( pGameMode->killPlayer() == false )
                    return DevCommandFailure::make( "actionplatformer.kill: the run is not playing or the player is already dead" );
                return DevCommandReply::ok( "actionplatformer.kill: the player died where it stood" );
            }
        };
    } // namespace

    // 첫 낱말이 오브젝트 이름이 아닌 씬 명령이다. 반사 개발 명령은 첫 낱말로 오브젝트를 받아 시나리오의 명령 줄이 바뀌므로 여기 남는다.
    SW_DEV_COMMAND( ActionPlatformerKill, "actionplatformer.kill", "actionplatformer.kill", "Kill the action platformer player where it stands (one life, then the stage's respawn rules)",
                    &ActionPlatformerGameModeComponentDevCommandsInternal::runKill );
} // namespace sw
