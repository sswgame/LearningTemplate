/**
 * @file AsyncFileIOSubsystemTestAccess.h
 * @brief 테스트가 `AsyncFileIOSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"

#if defined( SW_SHIPPING )
    #error "AsyncFileIOSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AsyncFileIOSubsystemTestAccess @brief `AsyncFileIOSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AsyncFileIOSubsystemTestAccess
    {
        static bool               isInitialized( const AsyncFileIOSubsystem& self ) { return self.isInitialized(); }
        static AsyncIOBackendType getBackendType( const AsyncFileIOSubsystem& self ) { return self.getBackendType(); }
        static bool               initialize( AsyncFileIOSubsystem& self, const AsyncFileIODesc& settings ) { return self.initialize( settings ); }
        static void               shutdown( AsyncFileIOSubsystem& self ) { self.shutdown(); }
    };
} // namespace sw
