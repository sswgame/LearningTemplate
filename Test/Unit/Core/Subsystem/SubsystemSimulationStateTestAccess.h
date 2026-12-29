/**
 * @file SubsystemSimulationStateTestAccess.h
 * @brief 테스트가 `SubsystemSimulationState` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Subsystem/Subsystem.h"

#if defined( SW_SHIPPING )
    #error "SubsystemSimulationStateTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SubsystemSimulationStateTestAccess @brief `SubsystemSimulationState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SubsystemSimulationStateTestAccess
    {
        static constexpr SubsystemSimulationStateType getType( const SubsystemSimulationState& self ) { return self._type; }
        template <typename TService, typename... Args>
        static constexpr decltype( auto ) isDeclaredBy( Args&&... args )
        {
            return SubsystemSimulationState::isDeclaredBy<TService>( std::forward<Args>( args )... );
        }
    };
} // namespace sw
