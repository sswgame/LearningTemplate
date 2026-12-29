/**
 * @file NavGridTestAccess.h
 * @brief 테스트가 `NavGrid` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

#if defined( SW_SHIPPING )
    #error "NavGridTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NavGridTestAccess @brief `NavGrid` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NavGridTestAccess
    {
        static void setCost( NavGrid& self, int32 x, int32 y, uint8 cost ) { self.setCost( x, y, cost ); }
    };
} // namespace sw
