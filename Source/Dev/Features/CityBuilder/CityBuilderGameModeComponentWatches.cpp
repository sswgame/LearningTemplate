/**
 * @file CityBuilderGameModeComponentWatches.cpp
 * @brief `CityBuilderGameModeComponent` 의 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 * @details 두 셈은 개발 전용 칸(`DevCounter`)이라 배포 형식에 감시 함수를 달 수 없어 여기 둔다. 다른 감시 값은 컴포넌트의 `FUNCTION( Watch )` 다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"

#include "Game/Framework/Kits/Genre/Strategy/CityBuilder/Component/CityBuilderGameModeComponent.h"

namespace sw
{
    SW_AUTOMATION_WATCH( cityBuildCount, "City.BuildCount", "Roads laid and buildings placed by commands this game (successes only)",
                         &AutomationComponentWatch::read<&CityBuilderGameModeComponent::getBuildCount>, Simulation );
    SW_AUTOMATION_WATCH( cityDemolishCount, "City.DemolishCount", "Tiles demolished by commands this game", &AutomationComponentWatch::read<&CityBuilderGameModeComponent::getDemolishCount>,
                         Simulation );
} // namespace sw
