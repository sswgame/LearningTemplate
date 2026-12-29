/**
 * @file LogOnceKeySetTestAccess.h
 * @brief 테스트가 `LogOnce::KeySet` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Log/LogOnce.h"

#if defined( SW_SHIPPING )
    #error "LogOnceKeySetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LogOnceKeySetTestAccess @brief `LogOnce::KeySet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LogOnceKeySetTestAccess
    {
        static size_t getCount( const LogOnce::KeySet& self )
        {
            ScopedSharedLock<shared_mutex> lock{ self._mutex };
            return self._uniqueClaimed.size();
        }
    };
} // namespace sw
