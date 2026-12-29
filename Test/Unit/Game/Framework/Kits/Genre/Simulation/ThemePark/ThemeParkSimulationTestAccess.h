/**
 * @file ThemeParkSimulationTestAccess.h
 * @brief 테스트가 `ThemeParkSimulation` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"

#if defined( SW_SHIPPING )
    #error "ThemeParkSimulationTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ThemeParkSimulationTestAccess @brief `ThemeParkSimulation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ThemeParkSimulationTestAccess
    {
        static bool admitGuest( ThemeParkSimulation& self, int32 cash, float32 minIntensity, float32 maxIntensity, float32 nauseaTolerance ) { return self.admitGuest( cash, minIntensity, maxIntensity, nauseaTolerance ); }
    };
} // namespace sw
