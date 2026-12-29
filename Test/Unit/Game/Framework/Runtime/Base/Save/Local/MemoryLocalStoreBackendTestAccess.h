/**
 * @file MemoryLocalStoreBackendTestAccess.h
 * @brief 테스트가 `MemoryLocalStoreBackend` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/scoped_lock.h"

#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "MemoryLocalStoreBackendTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MemoryLocalStoreBackendTestAccess @brief `MemoryLocalStoreBackend` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemoryLocalStoreBackendTestAccess
    {
        static constexpr const utf8* kMutexField = "_mutex";
        static constexpr const utf8* kFailNextWriteField = "_bFailNextWrite";

        static void failNextWrite( MemoryLocalStoreBackend& self )
        {
            scoped_lock<mutex> lock{ test::ReflectedFieldRead::edit<mutex>( self, kMutexField ) };
            test::ReflectedFieldRead::write<uint8>( self, kFailNextWriteField, SW_TRUE );
        }
    };
} // namespace sw
