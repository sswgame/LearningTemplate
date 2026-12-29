/**
 * @file AsyncFileIOSubsystemTestAccess.h
 * @brief 테스트가 `AsyncFileIOSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AsyncFileIOSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AsyncFileIOSubsystemTestAccess @brief `AsyncFileIOSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AsyncFileIOSubsystemTestAccess
    {
        static constexpr const utf8* kIsInitialized = "isInitialized";
        static constexpr const utf8* kGetBackendType = "getBackendType";
        static constexpr const utf8* kInitialize = "initialize";
        static constexpr const utf8* kShutdown = "shutdown";

        static bool               isInitialized( const AsyncFileIOSubsystem& self ) { return test::ReflectedMethod<bool()>::call( self, kIsInitialized ); }
        static AsyncIOBackendType getBackendType( const AsyncFileIOSubsystem& self ) { return test::ReflectedMethod<AsyncIOBackendType()>::call( self, kGetBackendType ); }
        static bool               initialize( AsyncFileIOSubsystem& self, const AsyncFileIODesc& settings ) { return test::ReflectedMethod<bool( const AsyncFileIODesc& )>::call( self, kInitialize, settings ); }
        static void               shutdown( AsyncFileIOSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kShutdown ); }
    };
} // namespace sw
