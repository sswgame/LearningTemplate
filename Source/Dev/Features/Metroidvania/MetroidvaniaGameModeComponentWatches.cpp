/**
 * @file MetroidvaniaGameModeComponentWatches.cpp
 * @brief `MetroidvaniaGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( metroidvaniaPhase, "Metroidvania.Phase", "MetroidvaniaPhase name of the metroidvania game", MetroidvaniaGameModeComponent, &MetroidvaniaGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( metroidvaniaResult, "Metroidvania.Result", "MatchResult name of the metroidvania game", MetroidvaniaGameModeComponent, &MetroidvaniaGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( metroidvaniaPlayerX, "Metroidvania.PlayerX", "Player body X (m)", MetroidvaniaGameModeComponent, &MetroidvaniaGameModeComponent::getPlayerX, Simulation );
    SW_AUTOMATION_GETTER_WATCH( metroidvaniaAbilities, "Metroidvania.Abilities", "Abilities gained", MetroidvaniaGameModeComponent, &MetroidvaniaGameModeComponent::getAbilityCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( metroidvaniaCurrency, "Metroidvania.Currency", "Currency carried", MetroidvaniaGameModeComponent, &MetroidvaniaGameModeComponent::getCurrency, Simulation );
    SW_AUTOMATION_GETTER_WATCH( metroidvaniaVisited, "Metroidvania.VisitedAreas", "Rooms visited", MetroidvaniaGameModeComponent, &MetroidvaniaGameModeComponent::getVisitedAreaCount, Simulation );
} // namespace sw
