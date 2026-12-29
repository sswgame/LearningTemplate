/**
 * @file MemoryLocalStoreBackendTestAccess.h
 * @brief 테스트가 `MemoryLocalStoreBackend` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/ScopedLock.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"

#if defined( SW_SHIPPING )
    #error "MemoryLocalStoreBackendTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MemoryLocalStoreBackendTestAccess @brief `MemoryLocalStoreBackend` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemoryLocalStoreBackendTestAccess
    {
        static void failNextWrite( MemoryLocalStoreBackend& self )
        {
            ScopedLock<mutex> lock{ self._mutex };
            self._bFailNextWrite = SW_TRUE;
        }
    };
} // namespace sw
