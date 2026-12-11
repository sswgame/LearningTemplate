/**
 * @file FightingGameModeComponentWatches.cpp
 * @brief `FightingGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    // 게터가 Runtime 기반(MatchGameModeComponent::getMatchResult)에 있다. 반사 감시 값은 그 형식에 이름 하나를 다는데 키트마다 이름이 달라 기반에 달 수 없고,
    // 키트에 같은 값을 내는 둘째 게터를 두면 정본이 둘이 되어 여기 남는다.
    SW_AUTOMATION_GETTER_WATCH( fightingMatchWinner, "Fighting.MatchWinner", "MatchResult name of the fighting match seen from the player", FightingGameModeComponent,
                                &FightingGameModeComponent::getMatchResult, Simulation );
} // namespace sw
