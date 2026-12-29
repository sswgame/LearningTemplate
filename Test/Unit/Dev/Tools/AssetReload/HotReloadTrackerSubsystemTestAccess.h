/**
 * @file HotReloadTrackerSubsystemTestAccess.h
 * @brief 테스트가 `HotReloadTrackerSubsystem` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/AssetReload/HotReloadTrackerSubsystem.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "HotReloadTrackerSubsystemTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct HotReloadTrackerSubsystemTestAccess @brief `HotReloadTrackerSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HotReloadTrackerSubsystemTestAccess
    {
        static constexpr const utf8* kCopyEntries = "copyEntries";
        static constexpr const utf8* kIsStale = "isStale";

        static vector<HotReloadTrackerEntry> copyEntries( const HotReloadTrackerSubsystem& self ) { return test::ReflectedMethod<vector<HotReloadTrackerEntry>()>::call( self, kCopyEntries ); }
        static bool                          isStale( const HotReloadTrackerSubsystem& self, HotReloadType source, string_view path ) { return test::ReflectedMethod<bool( HotReloadType, string_view )>::call( self, kIsStale, source, path ); }
    };
} // namespace sw
