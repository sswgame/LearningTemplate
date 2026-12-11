/**
 * @file MonsterCollectorGameModeComponentWatches.cpp
 * @brief `MonsterCollectorGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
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

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Component/MonsterCollectorGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorPhase, "MonsterCollector.Phase", "MonsterCollectorPhase name of the monster collector game", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorResult, "MonsterCollector.Result", "MatchResult name of the monster collector game", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorFoeHP, "MonsterCollector.FoeHP", "HP of the wild monster (0 outside a battle)", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getFoeHP, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorBallCount, "MonsterCollector.BallCount", "Balls left", MonsterCollectorGameModeComponent, &MonsterCollectorGameModeComponent::getRemainingBallCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorCaptures, "MonsterCollector.CaptureCount", "Monsters captured in this outing", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getCaptureCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorBattleCount, "MonsterCollector.BattleCount", "Battles opened in this outing", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getBattleCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorPartySize, "MonsterCollector.PartySize", "Monsters in the party", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getPartySize, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorLeaderXP, "MonsterCollector.LeaderXP", "Total experience of the first party monster", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getLeaderXP, Simulation );
    SW_AUTOMATION_GETTER_WATCH( monsterCollectorPlayerX, "MonsterCollector.PlayerX", "Absolute ground-plane X (m) of the player", MonsterCollectorGameModeComponent,
                                &MonsterCollectorGameModeComponent::getPlayerX, Simulation );
} // namespace sw
