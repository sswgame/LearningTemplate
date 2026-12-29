/**
 * @file ScopedTimerTestAccess.h
 * @brief 테스트가 `ScopedTimer` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Diagnostics/ScopedTimer.h"

#if defined( SW_SHIPPING )
    #error "ScopedTimerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ScopedTimerTestAccess @brief `ScopedTimer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScopedTimerTestAccess
    {
        static Duration getElapsed( const ScopedTimer& self ) { return self.getElapsed(); }
    };
} // namespace sw
