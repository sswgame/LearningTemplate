/**
 * @file NileGameModeComponentWatches.cpp
 * @brief `NileGameModeComponent` 의 자동화 감시 값입니다. `Dev/` 라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Dev/Engine/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Samples/Playground/NileCity/NileGameModeComponent.h"

namespace sw
{
    SW_AUTOMATION_GETTER_WATCH( nileMonth, "Nile.Month", "Months the city has run", NileGameModeComponent, &NileGameModeComponent::getMonthCount, Simulation );
} // namespace sw
