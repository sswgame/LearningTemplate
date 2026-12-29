/**
 * @file AssetStreamingQueueSubsystemTestAccess.h
 * @brief 테스트가 `AssetStreamingQueueSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Concurrency/scoped_lock.h"

#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetStreamingQueueSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetStreamingQueueSubsystemTestAccess @brief `AssetStreamingQueueSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetStreamingQueueSubsystemTestAccess
    {
        static constexpr const utf8* kMutexField = "_mutex";
        static constexpr const utf8* kMapPathField = "_mapPath";
        static constexpr const utf8* kShutdown = "shutdown";

        static size_t getPendingCount( const AssetStreamingQueueSubsystem& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            return static_cast<size_t>( ContainerUtil::countIf( test::ReflectedFieldRead::readReference<unordered_map<string, AssetStreamingQueueSubsystem::PathState>>( self, kMapPathField ), []( const auto& entry )
            { return entry.second._bActive; } ) );
        }
        static void shutdown( AssetStreamingQueueSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kShutdown ); }
    };
} // namespace sw
