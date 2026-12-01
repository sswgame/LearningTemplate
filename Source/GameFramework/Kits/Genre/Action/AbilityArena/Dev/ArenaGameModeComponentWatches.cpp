/**
 * @file ArenaGameModeComponentWatches.cpp
 * @brief `ArenaGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Automation/Watch/AutomationWatchRegistry.h"
#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Serialization/Format/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "GameFramework/Kits/Genre/Action/AbilityArena/ArenaProjectileQuery.h"
#include "GameFramework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "GameFramework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"
#include "GameFramework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "GameFramework/Runtime/Character/Combat/Projectile/ResolvedShot.h"
#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "GameFramework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "GameFramework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "GameFramework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

namespace sw
{
    namespace
    {
        struct ArenaGameModeComponentWatchesInternal
        {
            [[nodiscard]] static bool tryGetPlayerX( const ArenaGameModeComponent& gameMode, float64& outValue )
            {
                float3 position{};
                if ( gameMode.findUnitPosition( gameMode.getPlayerObject(), position ) == false )
                    return false;
                outValue = static_cast<float64>( position._x );
                return true;
            }

            [[nodiscard]] static bool tryGetPlayerZ( const ArenaGameModeComponent& gameMode, float64& outValue )
            {
                float3 position{};
                if ( gameMode.findUnitPosition( gameMode.getPlayerObject(), position ) == false )
                    return false;
                outValue = static_cast<float64>( position._z );
                return true;
            }

            /** @brief 감시 값 `Arena.PlayerControllerKind` 입니다. 자동 전투 AI 가 쥐었으면 `AI`, 아니면 `Player` 입니다. */
            [[nodiscard]] static bool tryGetPlayerControllerKind( const ArenaGameModeComponent& gameMode, AutomationWatchValue& outValue )
            {
                outValue.setEnum( gameMode.isPlayerDrivenByAI() ? PawnControllerKind::AI : PawnControllerKind::Player );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_COMPONENT_WATCH( arenaPlayerX, "Arena.PlayerX", "World X of the arena player", ArenaGameModeComponent, &ArenaGameModeComponentWatchesInternal::tryGetPlayerX, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( arenaPlayerZ, "Arena.PlayerZ", "World Z of the arena player", ArenaGameModeComponent, &ArenaGameModeComponentWatchesInternal::tryGetPlayerZ, Simulation );
    SW_AUTOMATION_GETTER_WATCH( arenaPlayerShotCount, "Arena.PlayerShotCount", "Projectiles the player team fired this game", ArenaGameModeComponent, &ArenaGameModeComponent::getPlayerShotCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( arenaKillCount, "Arena.KillCount", "Enemies felled this game", ArenaGameModeComponent, &ArenaGameModeComponent::getKillCount, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( arenaPlayerControllerKind, "Arena.PlayerControllerKind", "PawnControllerKind name of who holds the player (AI is the auto battle AI)", ArenaGameModeComponent,
                                   &ArenaGameModeComponentWatchesInternal::tryGetPlayerControllerKind, Simulation );
} // namespace sw
