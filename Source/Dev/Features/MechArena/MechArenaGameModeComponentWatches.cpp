/**
 * @file MechArenaGameModeComponentWatches.cpp
 * @brief `MechArenaGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/Component/MechArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( mechArenaEnded, "MechArena.Ended", "1 when the mech arena match is over", MechArenaGameModeComponent, &MechArenaGameModeComponent::getEnded, Simulation );
    SW_AUTOMATION_GETTER_WATCH( mechArenaPlayerState, "MechArena.PlayerState", "MechPilotState name of the player pilot", MechArenaGameModeComponent,
                                &MechArenaGameModeComponent::getPlayerState, Simulation );
    SW_AUTOMATION_GETTER_WATCH( mechArenaPlayerAmmo, "MechArena.PlayerAmmo", "Magazine of the player's main weapon", MechArenaGameModeComponent, &MechArenaGameModeComponent::getPlayerAmmo, Simulation );
    SW_AUTOMATION_GETTER_WATCH( mechArenaEnemyGauge, "MechArena.EnemyGauge", "Cost gauge left for the enemy team", MechArenaGameModeComponent, &MechArenaGameModeComponent::getEnemyGauge, Simulation );
} // namespace sw
