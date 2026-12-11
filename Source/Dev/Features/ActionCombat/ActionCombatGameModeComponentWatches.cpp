/**
 * @file ActionCombatGameModeComponentWatches.cpp
 * @brief `ActionCombatGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/Component/ActionCombatGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( actionCombatPhase, "ActionCombat.Phase", "ActionCombatPhase name of the action combat game", ActionCombatGameModeComponent,
                                &ActionCombatGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( actionCombatResult, "ActionCombat.Result", "MatchResult name of the action combat game", ActionCombatGameModeComponent,
                                &ActionCombatGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( actionCombatAlive, "ActionCombat.Alive", "Living enemies in the action combat room", ActionCombatGameModeComponent,
                                &ActionCombatGameModeComponent::getAliveEnemyCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( actionCombatPlayerHP, "ActionCombat.PlayerHP", "Player HP in the action combat run", ActionCombatGameModeComponent, &ActionCombatGameModeComponent::getPlayerHP, Simulation );
    SW_AUTOMATION_GETTER_WATCH( actionCombatPlayerX, "ActionCombat.PlayerX", "Player room-plane X (m) in the action combat run", ActionCombatGameModeComponent,
                                &ActionCombatGameModeComponent::getPlayerX, Simulation );
} // namespace sw
