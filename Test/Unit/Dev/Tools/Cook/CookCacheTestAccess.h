/**
 * @file CookCacheTestAccess.h
 * @brief 테스트가 `CookCache` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Tools/Cook/CookCache.h"

#if defined( SW_SHIPPING )
    #error "CookCacheTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CookCacheTestAccess @brief `CookCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CookCacheTestAccess
    {
        static const CookStats& getStats( const CookCache& self ) { return self._stats; }
        static AbsolutePath     makeRecordPath( const CookCache& self, string_view outputID ) { return self.makeRecordPath( outputID ); }
    };
} // namespace sw
