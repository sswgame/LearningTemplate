/**
 * @file RestaurantGameModeComponentWatches.cpp
 * @brief `RestaurantGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Simulation/RestaurantSim/Component/RestaurantGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( restaurantPhase, "Restaurant.Phase", "RestaurantPhase name of the restaurant", RestaurantGameModeComponent,
                                &RestaurantGameModeComponent::getPhase, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantResult, "Restaurant.Result", "MatchResult name of the restaurant", RestaurantGameModeComponent,
                                &RestaurantGameModeComponent::getMatchResult, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantDay, "Restaurant.Day", "Business day (1 = first)", RestaurantGameModeComponent, &RestaurantGameModeComponent::getDay, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantGold, "Restaurant.Gold", "Gold of the restaurant", RestaurantGameModeComponent, &RestaurantGameModeComponent::getGold, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantServed, "Restaurant.Served", "Customers who paid today", RestaurantGameModeComponent, &RestaurantGameModeComponent::getServed, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantTotalProfit, "Restaurant.TotalProfit", "Profit of the closed days", RestaurantGameModeComponent, &RestaurantGameModeComponent::getTotalProfit, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantReputation, "Restaurant.Reputation", "Reputation among the guests", RestaurantGameModeComponent, &RestaurantGameModeComponent::getReputation, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantCookLevel, "Restaurant.BestCookLevel", "Highest level among the cooks", RestaurantGameModeComponent, &RestaurantGameModeComponent::getBestCookLevel, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantStations, "Restaurant.Stations", "Cooking stations for the first dish", RestaurantGameModeComponent, &RestaurantGameModeComponent::getFirstStationCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( restaurantMenuPrice, "Restaurant.MenuPrice", "Menu price of the first dish", RestaurantGameModeComponent, &RestaurantGameModeComponent::getFirstMenuPrice, Simulation );
} // namespace sw
