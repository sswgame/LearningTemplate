/**
 * @file LoadBotMetricsTestAccess.h
 * @brief 테스트가 `LoadBotMetrics` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Programs/OnlineLoadBot/LoadBotMetrics.h"

#if defined( SW_SHIPPING )
    #error "LoadBotMetricsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LoadBotMetricsTestAccess @brief `LoadBotMetrics` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LoadBotMetricsTestAccess
    {
        static void  summarize( const LoadBotMetrics& self, vector<LoadBotActionSummary>& outListSummary ) { self.summarize( outListSummary ); }
        static int64 getErrorKeyCount( const LoadBotMetrics& self, string_view errorKey ) { return self.getErrorKeyCount( errorKey ); }
    };
} // namespace sw
