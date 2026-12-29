/**
 * @file PlatformFileUtilTestAccess.h
 * @brief 테스트가 `PlatformFileUtil` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/File/PlatformFileUtil.h"

#if defined( SW_SHIPPING )
    #error "PlatformFileUtilTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PlatformFileUtilTestAccess @brief `PlatformFileUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlatformFileUtilTestAccess
    {
        static PlatformFileUtil::ReadObserverSuspension  suspendReadObserver() { return PlatformFileUtil::suspendReadObserver(); }
        static PlatformFileUtil::WriteObserverSuspension suspendWriteObserver() { return PlatformFileUtil::suspendWriteObserver(); }
    };
} // namespace sw
