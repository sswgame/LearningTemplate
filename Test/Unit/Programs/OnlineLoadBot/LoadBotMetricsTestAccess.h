/**
 * @file LoadBotMetricsTestAccess.h
 * @brief 테스트가 `LoadBotMetrics` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Programs/OnlineLoadBot/LoadBotMetrics.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "LoadBotMetricsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LoadBotMetricsTestAccess @brief `LoadBotMetrics` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LoadBotMetricsTestAccess
    {
        static constexpr const utf8* kSummarize = "summarize";
        static constexpr const utf8* kGetErrorKeyCount = "getErrorKeyCount";

        static void  summarize( const LoadBotMetrics& self, vector<LoadBotActionSummary>& outListSummary ) { test::ReflectedMethod<void( vector<LoadBotActionSummary>& )>::call( self, kSummarize, outListSummary ); }
        static int64 getErrorKeyCount( const LoadBotMetrics& self, string_view errorKey ) { return test::ReflectedMethod<int64( string_view )>::call( self, kGetErrorKeyCount, errorKey ); }
    };
} // namespace sw
