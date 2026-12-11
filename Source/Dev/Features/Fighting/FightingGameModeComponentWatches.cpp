/**
 * @file FightingGameModeComponentWatches.cpp
 * @brief `FightingGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( fightingMatchWinner, "Fighting.MatchWinner", "MatchResult name of the fighting match seen from the player", FightingGameModeComponent,
                                &FightingGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( fightingRound, "Fighting.Round", "Fighting round number (1 = first)", FightingGameModeComponent, &FightingGameModeComponent::getRound, Simulation );
    SW_AUTOMATION_GETTER_WATCH( fightingOpponentHealth, "Fighting.OpponentHealth", "Health of the opponent fighter", FightingGameModeComponent, &FightingGameModeComponent::getOpponentHealth, Simulation );
    SW_AUTOMATION_GETTER_WATCH( fightingPlayerState, "Fighting.PlayerState", "FighterState name of the player fighter", FightingGameModeComponent,
                                &FightingGameModeComponent::getPlayerState, Simulation );
} // namespace sw
