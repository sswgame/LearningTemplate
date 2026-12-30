/**
 * @file CityBuilderGameModeComponentWatches.cpp
 * @brief `CityBuilderGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details 두 셈은 개발 전용 칸(`DevCounter`)이라 배포 형식에 감시 함수를 달 수 없어 여기 둔다. 다른 감시 값은 컴포넌트의 `FUNCTION( Watch )` 다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCityBuilderGameModeWatchesField{};
        template <>
        constexpr PrivateField<&CityBuilderGameModeComponent::_buildCount> kCityBuilderGameModeWatchesField<struct BuildCount>{};
        template <>
        constexpr PrivateField<&CityBuilderGameModeComponent::_demolishCount> kCityBuilderGameModeWatchesField<struct DemolishCount>{};

        /** @brief 이번 판에 명령으로 깔거나 지은 수입니다. */
        [[nodiscard]] bool tryGetBuildCount( const CityBuilderGameModeComponent& gameMode, float64& outValue )
        {
            outValue = static_cast<float64>( kCityBuilderGameModeWatchesField<BuildCount>.read( gameMode ).get() );
            return true;
        }

        /** @brief 이번 판에 명령으로 허문 수입니다. */
        [[nodiscard]] bool tryGetDemolishCount( const CityBuilderGameModeComponent& gameMode, float64& outValue )
        {
            outValue = static_cast<float64>( kCityBuilderGameModeWatchesField<DemolishCount>.read( gameMode ).get() );
            return true;
        }
    } // namespace

    SW_AUTOMATION_WATCH( cityBuildCount, "City.BuildCount", "Roads laid and buildings placed by commands this game (successes only)",
                         &AutomationComponentWatch::read<&tryGetBuildCount>, Simulation );
    SW_AUTOMATION_WATCH( cityDemolishCount, "City.DemolishCount", "Tiles demolished by commands this game", &AutomationComponentWatch::read<&tryGetDemolishCount>,
                         Simulation );
} // namespace sw
