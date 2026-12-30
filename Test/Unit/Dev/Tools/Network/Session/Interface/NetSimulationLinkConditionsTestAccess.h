/**
 * @file NetSimulationLinkConditionsTestAccess.h
 * @brief 테스트가 `NetSimulationLinkConditions` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#if defined( SW_SHIPPING )
    #error "NetSimulationLinkConditionsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NetSimulationLinkConditionsTestAccess @brief `NetSimulationLinkConditions` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetSimulationLinkConditionsTestAccess
    {
        static NetSimulationLinkConditions makeSymmetric( const NetEmulationConditions& conditions ) { return NetSimulationLinkConditions{ conditions, conditions }; }
    };
} // namespace sw
