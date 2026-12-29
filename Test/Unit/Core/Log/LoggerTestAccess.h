/**
 * @file LoggerTestAccess.h
 * @brief 테스트가 `Logger` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Log/Logger.h"

#if defined( SW_SHIPPING )
    #error "LoggerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LoggerTestAccess @brief `Logger` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LoggerTestAccess
    {
        static Logger::GlobalBackendSuspension suspendGlobalBackend() { return Logger::suspendGlobalBackend(); }
        static void                            setRuntimeVerbosity( LogLevel level ) { Logger::setRuntimeVerbosity( level ); }
        static LogLevel                        getRuntimeVerbosity() { return Logger::getRuntimeVerbosity(); }
    };
} // namespace sw
