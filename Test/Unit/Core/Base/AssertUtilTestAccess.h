/**
 * @file AssertUtilTestAccess.h
 * @brief 테스트가 `AssertUtil` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/Macros.h"

#if defined( SW_SHIPPING )
    #error "AssertUtilTestAccess.h is test-only"
#endif

namespace sw::internal
{
    /** @struct AssertUtilTestAccess @brief `AssertUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssertUtilTestAccess
    {
#if defined( SW_DO_CHECKS )
        static void   beginAssertCapture() noexcept { AssertUtil::beginAssertCapture(); }
        static void   endAssertCapture() noexcept { AssertUtil::endAssertCapture(); }
        static uint32 getCapturedAssertCount() noexcept { return AssertUtil::getCapturedAssertCount(); }
#endif
    };
} // namespace sw::internal
