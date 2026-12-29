/**
 * @file ShutdownSignalTestAccess.h
 * @brief 테스트가 `ShutdownSignal` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Network/Server/ShutdownSignal.h"

#if defined( SW_SHIPPING )
    #error "ShutdownSignalTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ShutdownSignalTestAccess @brief `ShutdownSignal` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShutdownSignalTestAccess
    {
        static bool isRequested() { return ShutdownSignal::getRequestedCause() != ShutdownCause::None; }
    };
} // namespace sw
