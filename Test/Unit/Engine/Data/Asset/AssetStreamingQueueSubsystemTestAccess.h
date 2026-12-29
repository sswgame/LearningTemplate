/**
 * @file AssetStreamingQueueSubsystemTestAccess.h
 * @brief 테스트가 `AssetStreamingQueueSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Concurrency/ScopedLock.h"

#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"

#if defined( SW_SHIPPING )
    #error "AssetStreamingQueueSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetStreamingQueueSubsystemTestAccess @brief `AssetStreamingQueueSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetStreamingQueueSubsystemTestAccess
    {
        static size_t getPendingCount( const AssetStreamingQueueSubsystem& self )
        {
            ScopedLock<mutex> lock{ self._mutex };
            return static_cast<size_t>( ContainerUtil::countIf( self._pathMap, []( const auto& entry )
            { return entry.second._bActive; } ) );
        }
        static void shutdown( AssetStreamingQueueSubsystem& self ) { self.shutdown(); }
    };
} // namespace sw
