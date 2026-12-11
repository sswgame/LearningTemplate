/**
 * @file ActionPlatformerGameModeComponentWatches.cpp
 * @brief `ActionPlatformerGameModeComponent` 의 개발 명령 · 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionStageRun.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ActionPlatformerGameModeComponentWatchesInternal
        {
            /** @brief 활성 씬의 플랫포머 디렉터입니다. 없으면 nullptr 입니다(개발 명령이 그 까닭으로 답한다). */
            [[nodiscard]] static ActionPlatformerGameModeComponent* findGameMode( const SceneIterationKey& key )
            {
                const SceneSubsystem* const        pScenes   = game::findSubsystem<SceneSubsystem>();
                const Scene* const                 pScene    = pScenes != nullptr ? pScenes->getActiveScene() : nullptr;
                GameObjectManager* const           pManager  = pScene != nullptr ? pScene->getObjectManager() : nullptr;
                ActionPlatformerGameModeComponent* pGameMode = nullptr;
                // 감시 값(ActionPlatformer.*)과 같은 길 — 타입 버킷 순회다. 컴포넌트 등록부(getAll)는 이 씬에서 디렉터를 돌려주지 않았다(통합 확인).
                if ( pManager != nullptr )
                {
                    pManager->forEachComponentOfType<ActionPlatformerGameModeComponent>( key, [&pGameMode]( ActionPlatformerGameModeComponent* pFound )
                    {
                        if ( pGameMode == nullptr )
                            pGameMode = pFound;
                    } );
                }
                return pGameMode;
            }

            /** @brief 감시 값 `ActionPlatformer.LastRespawnPolicy` 입니다. 아직 부활하지 않았으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetLastRespawnPolicy( const ActionPlatformerGameModeComponent& gameMode, AutomationWatchValue& outValue )
            {
                RespawnPolicyKind policy = RespawnPolicyKind::LastCheckpoint;
                if ( gameMode.findLastRespawnPolicy( policy ) == false )
                    return false;
                outValue.setEnum( policy );
                return true;
            }

            static DevCommandResult runKill( const SceneIterationKey& key, const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                ActionPlatformerGameModeComponent* const pGameMode = findGameMode( key );
                if ( pGameMode == nullptr )
                    return DevCommandFailure::make( "actionplatformer.kill: no action platformer game mode in the active scene" );
                if ( pGameMode->killPlayer() == false )
                    return DevCommandFailure::make( "actionplatformer.kill: the run is not playing or the player is already dead" );
                return DevCommandReply::ok( "actionplatformer.kill: the player died where it stood" );
            }
        };
    } // namespace

    // 첫 낱말이 오브젝트 이름이 아닌 씬 명령이다. 반사 개발 명령은 첫 낱말로 오브젝트를 받아 시나리오의 명령 줄이 바뀌므로 여기 남는다.
    SW_DEV_SCENE_COMMAND( ActionPlatformerKill, "actionplatformer.kill", "actionplatformer.kill", "Kill the action platformer player where it stands (one life, then the stage's respawn rules)",
                          &ActionPlatformerGameModeComponentWatchesInternal::runKill );
    // 첫 부활 전에는 값이 없어야 한다. 반사 감시 값은 "값 없음" 을 낼 길이 없어 여기 남는다.
    SW_AUTOMATION_COMPONENT_WATCH( actionPlatformerLastRespawnPolicy, "ActionPlatformer.LastRespawnPolicy", "RespawnPolicyKind name of the last respawn (no value before the first one)",
                                   ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponentWatchesInternal::tryGetLastRespawnPolicy, Simulation );
} // namespace sw
