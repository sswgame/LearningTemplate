/**
 * @file OnceKeySetTestAccess.h
 * @brief 테스트가 `OnceKeySet` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Log/LogOnce.h"

#if defined( SW_SHIPPING )
    #error "OnceKeySetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct OnceKeySetTestAccess @brief `OnceKeySet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OnceKeySetTestAccess
    {
        static size_t getCount( const OnceKeySet& self )
        {
            ScopedSharedLock<shared_mutex> lock{ self._mutex };
            return self._uniqueClaimed.size();
        }
    };
} // namespace sw
