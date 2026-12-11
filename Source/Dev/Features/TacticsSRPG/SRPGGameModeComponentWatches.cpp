/**
 * @file SRPGGameModeComponentWatches.cpp
 * @brief `SRPGGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCombatResult.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( srpgPhaseTeam, "SRPG.PhaseTeam", "Team number whose phase it is (0 player, 1 enemy, 2 third)", SRPGGameModeComponent, &SRPGGameModeComponent::getPhaseTeam, Simulation );
    SW_AUTOMATION_GETTER_WATCH( srpgTurn, "SRPG.Turn", "Battle turn (1 = first)", SRPGGameModeComponent, &SRPGGameModeComponent::getTurn, Simulation );
    SW_AUTOMATION_GETTER_WATCH( srpgResult, "SRPG.Result", "MatchResult name of the battle", SRPGGameModeComponent, &SRPGGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( srpgSelected, "SRPG.Selected", "Selected unit slot (-1 = none)", SRPGGameModeComponent, &SRPGGameModeComponent::getSelectedUnit, Simulation );
    SW_AUTOMATION_GETTER_WATCH( srpgEnemies, "SRPG.EnemiesAlive", "Living enemy units", SRPGGameModeComponent, &SRPGGameModeComponent::getEnemiesAlive, Simulation );
    SW_AUTOMATION_GETTER_WATCH( srpgPlayers, "SRPG.PlayersAlive", "Living player units", SRPGGameModeComponent, &SRPGGameModeComponent::getPlayersAlive, Simulation );
    SW_AUTOMATION_GETTER_WATCH( srpgLevelUps, "SRPG.LevelUps", "Level-ups left in the battle growth log (pilot and unit)", SRPGGameModeComponent, &SRPGGameModeComponent::getLevelUps, Simulation );
} // namespace sw
