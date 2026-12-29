/**
 * @file LogContextTestAccess.h
 * @brief 테스트가 `LogContext` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Log/LogRecord.h"

#if defined( SW_SHIPPING )
    #error "LogContextTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LogContextTestAccess @brief `LogContext` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LogContextTestAccess
    {
        static bool isEmpty( const LogContext& self ) { return self.isEmpty(); }
    };
} // namespace sw
