/**
 * @file ContentHashCacheSubsystemTestAccess.h
 * @brief 테스트가 `ContentHashCacheSubsystem` 의 비공개 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Concurrency/DevCounter.h"

#include "Engine/Data/Content/ContentHash.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "ContentHashCacheSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ContentHashCacheSubsystemTestAccess @brief `ContentHashCacheSubsystem` 의 비공개 값을 테스트에 엽니다. */
    struct ContentHashCacheSubsystemTestAccess
    {
        static constexpr const utf8* kHashedByteCountField = "_hashedByteCount";

        /** @brief 이 캐시가 해시하려고 읽은 파일 바이트의 누적입니다. */
        static uint64 getHashedByteCount( const ContentHashCacheSubsystem& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kHashedByteCountField ).get(); }
    };
} // namespace sw
