/**
 * @file WorldClockTestAccess.h
 * @brief 테스트가 `WorldClock` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#if defined( SW_SHIPPING )
    #error "WorldClockTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct WorldClockTestAccess @brief `WorldClock` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WorldClockTestAccess
    {
        static bool setTime( WorldClock& self, int32 day, float32 hour ) { return self.setTime( day, hour ); }
    };
} // namespace sw
