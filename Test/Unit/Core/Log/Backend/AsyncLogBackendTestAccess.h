/**
 * @file AsyncLogBackendTestAccess.h
 * @brief 테스트가 `AsyncLogBackend` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/Log/Output/ILogOutput.h"

#if defined( SW_SHIPPING )
    #error "AsyncLogBackendTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AsyncLogBackendTestAccess @brief `AsyncLogBackend` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AsyncLogBackendTestAccess
    {
        static bool addOutput( AsyncLogBackend& self, unique_ptr<ILogOutput> output ) { return self.addOutput( std::move( output ) ); }
    };
} // namespace sw
