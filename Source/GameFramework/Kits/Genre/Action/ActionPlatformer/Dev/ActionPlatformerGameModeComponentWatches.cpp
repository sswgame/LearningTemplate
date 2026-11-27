/**
 * @file ActionPlatformerGameModeComponentWatches.cpp
 * @brief `ActionPlatformerGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Foundation/Constants.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Automation/Watch/AutomationWatch.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/Action/ActionPlatformer/ActionStageRun.h"
#include "GameFramework/Kits/Genre/Action/ActionPlatformer/Component/ActionPlatformerGameModeComponent.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ActionPlatformerGameModeComponentWatchesInternal
        {
            /** @brief 감시 값 `ActionPlatformer.LastRespawnPolicy` 입니다. 아직 부활하지 않았으면 값이 없습니다. */
            [[nodiscard]] static bool readLastRespawnPolicy( const ActionPlatformerGameModeComponent& gameMode, AutomationWatchValue& outValue )
            {
                RespawnPolicyKind policy = RespawnPolicyKind::LastCheckpoint;
                if ( gameMode.findLastRespawnPolicy( policy ) == false )
                    return false;
                outValue.setEnum( policy );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_GETTER_WATCH( actionPlatformerState, "ActionPlatformer.State", "ActionStageState name of the action platformer run",
                                ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponent::getRunState );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerCheckpoint, "ActionPlatformer.Checkpoint", "Last checkpoint index passed (-1 = the stage start)", ActionPlatformerGameModeComponent,
                                &ActionPlatformerGameModeComponent::getCheckpointIndex );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerSecrets, "ActionPlatformer.Secrets", "Secrets picked up (committed and carried)", ActionPlatformerGameModeComponent,
                                &ActionPlatformerGameModeComponent::getSecretCount );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerLives, "ActionPlatformer.Lives", "Lives left", ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponent::getLives );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerScore, "ActionPlatformer.Score", "Run score 0..100 (time, hits, secrets)", ActionPlatformerGameModeComponent,
                                &ActionPlatformerGameModeComponent::getScore );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerPlayerX, "ActionPlatformer.PlayerX", "Player body world X", ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponent::getPlayerX );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerPlayerY, "ActionPlatformer.PlayerY", "Player body world Y", ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponent::getPlayerY );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerRespawnPhase, "ActionPlatformer.RespawnPhase", "RespawnPhase name of the respawn flow", ActionPlatformerGameModeComponent,
                                &ActionPlatformerGameModeComponent::getRespawnPhase );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerRespawns, "ActionPlatformer.Respawns", "Times the player stood up again", ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponent::getRespawnCount );
    SW_AUTOMATION_COMPONENT_WATCH( actionPlatformerLastRespawnPolicy, "ActionPlatformer.LastRespawnPolicy", "RespawnPolicyKind name of the last respawn (no value before the first one)",
                                   ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponentWatchesInternal::readLastRespawnPolicy );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerLastRespawnShift, "ActionPlatformer.LastRespawnShift", "Distance between where the player died and where it stood up last time (m)",
                                ActionPlatformerGameModeComponent, &ActionPlatformerGameModeComponent::getLastRespawnShift );
    SW_AUTOMATION_GETTER_WATCH( actionPlatformerInPlaceUses, "ActionPlatformer.InPlaceUses", "Respawns used by the in-place policy", ActionPlatformerGameModeComponent,
                                &ActionPlatformerGameModeComponent::getInPlaceUses );
} // namespace sw
