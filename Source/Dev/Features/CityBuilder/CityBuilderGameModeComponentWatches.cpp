/**
 * @file CityBuilderGameModeComponentWatches.cpp
 * @brief `CityBuilderGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

namespace sw
{
    namespace
    {
        struct CityBuilderGameModeComponentWatchesInternal
        {
            /** @brief 감시 값 `City.Money` 입니다. 금고가 없으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetMoney( const CityBuilderGameModeComponent& gameMode, float64& outValue )
            {
                const Wallet* const pCityWallet = gameMode.findCityWallet();
                if ( pCityWallet == nullptr )
                    return false;
                outValue = static_cast<float64>( pCityWallet->getBalance( gameMode.getCity().getCurrency() ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_GETTER_WATCH( cityPopulation, "City.Population", "Population of the city", CityBuilderGameModeComponent, &CityBuilderGameModeComponent::getPopulation, Simulation );
    SW_AUTOMATION_COMPONENT_WATCH( cityMoney, "City.Money", "Money in the city treasury", CityBuilderGameModeComponent, &CityBuilderGameModeComponentWatchesInternal::tryGetMoney, Simulation );
    SW_AUTOMATION_GETTER_WATCH( cityBuildCount, "City.BuildCount", "Roads laid and buildings placed by commands this game (successes only)", CityBuilderGameModeComponent,
                                &CityBuilderGameModeComponent::getBuildCount, Simulation );
    SW_AUTOMATION_GETTER_WATCH( cityDemolishCount, "City.DemolishCount", "Tiles demolished by commands this game", CityBuilderGameModeComponent, &CityBuilderGameModeComponent::getDemolishCount, Simulation );
} // namespace sw
