/**
 * @file InfectedComponentTestAccess.h
 * @brief 테스트가 `InfectedComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Survival/InfectedComponent.h"

#if defined( SW_SHIPPING )
    #error "InfectedComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InfectedComponentTestAccess @brief `InfectedComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InfectedComponentTestAccess
    {
        static bool isCrawling( const InfectedComponent& self ) { return self.isCrawling(); }
    };
} // namespace sw
