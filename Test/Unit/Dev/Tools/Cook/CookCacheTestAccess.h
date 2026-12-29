/**
 * @file CookCacheTestAccess.h
 * @brief 테스트가 `CookCache` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Cook/CookCache.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CookCacheTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CookCacheTestAccess @brief `CookCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CookCacheTestAccess
    {
        static constexpr const utf8* kStatsField = "_stats";
        static constexpr const utf8* kMakeRecordPath = "makeRecordPath";

        static const CookStats& getStats( const CookCache& self ) { return test::ReflectedFieldRead::readReference<CookStats>( self, kStatsField ); }
        static AbsolutePath     makeRecordPath( const CookCache& self, string_view outputID ) { return test::ReflectedMethod<AbsolutePath( string_view )>::call( self, kMakeRecordPath, outputID ); }
    };
} // namespace sw
