/**
 * @file JRPGGameModeComponentWatches.cpp
 * @brief `JRPGGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Component/JRPGGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( jrpgPhase, "JRPG.Phase", "JRPGGamePhase name of the JRPG game", JRPGGameModeComponent, &JRPGGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgResult, "JRPG.Result", "MatchResult name of the JRPG game", JRPGGameModeComponent, &JRPGGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgCommandMember, "JRPG.CommandMember", "Party member whose battle command is awaited (-1 = none)", JRPGGameModeComponent,
                                &JRPGGameModeComponent::getCommandMember, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgEnemies, "JRPG.EnemiesAlive", "Living enemies of the current battle (0 outside a battle)", JRPGGameModeComponent, &JRPGGameModeComponent::getEnemiesAlive, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgBattleCount, "JRPG.BattleCount", "Battles opened in this run", JRPGGameModeComponent, &JRPGGameModeComponent::getBattleCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgBattleRound, "JRPG.BattleRound", "Rounds resolved in the current or last battle", JRPGGameModeComponent, &JRPGGameModeComponent::getBattleRound, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgTimingStep, "JRPG.TimingStep", "Timed swing awaited (member index, member count = block, -1 = none)", JRPGGameModeComponent, &JRPGGameModeComponent::getTimingStep, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgTimingElapsed, "JRPG.TimingElapsed", "Seconds since the awaited swing started", JRPGGameModeComponent, &JRPGGameModeComponent::getTimingElapsed, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgTimedCount, "JRPG.TimedCount", "Timed hits and blocks landed in this run", JRPGGameModeComponent, &JRPGGameModeComponent::getTimedCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgLeaderAttack, "JRPG.LeaderAttack", "Attack of the first party member (strength and gear)", JRPGGameModeComponent,
                                &JRPGGameModeComponent::getLeaderAttack, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgClassChanges, "JRPG.ClassChanges", "Class changes in this run", JRPGGameModeComponent, &JRPGGameModeComponent::getClassChangeCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgGold, "JRPG.Gold", "Gold held by the party", JRPGGameModeComponent, &JRPGGameModeComponent::getGold, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgLeaderHP, "JRPG.LeaderHP", "HP of the first party member", JRPGGameModeComponent, &JRPGGameModeComponent::getLeaderHP, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgLeaderXP, "JRPG.LeaderXP", "Experience of the first party member", JRPGGameModeComponent, &JRPGGameModeComponent::getLeaderXP, Simulation );
    SW_AUTOMATION_GETTER_WATCH( jrpgPlayerX, "JRPG.PlayerX", "Absolute ground-plane X (m) of the party", JRPGGameModeComponent, &JRPGGameModeComponent::getPlayerX, Simulation );
} // namespace sw
