/**
 * @file CacheStatsHandleTestAccess.h
 * @brief 테스트가 `CacheStatsHandle` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Diagnostics/CacheStats.h"

#if defined( SW_SHIPPING )
    #error "CacheStatsHandleTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CacheStatsHandleTestAccess @brief `CacheStatsHandle` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CacheStatsHandleTestAccess
    {
        static bool                      isValid( const CacheStatsHandle& self ) { return self._pCounters != nullptr; }
        static const CacheStatsCounters* getCounters( const CacheStatsHandle& self ) { return self._pCounters; }
    };
} // namespace sw
