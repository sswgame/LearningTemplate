/**
 * @file TestLocalizedTextBench.cpp
 * @brief 그리기 루프의 `SW_LOCKEYFORMAT` 한 번(키 찾기 + 포맷 + 결과 `string`)과 포맷만의 비용(ns)입니다. 시간 문턱은 두지 않고 값을 로그(`LocalizedTextBenchTest.FormatCost`)로 남긴다.
 * @details 재는 법: Release `App --test --test-run-disabled --test-filter=LocalizedTextBenchTest.*` 5 번, 줄마다 중앙값. 에디터 그리기 루프의 `SW_LOCKEYFORMAT` 을
 *          프레임마다 캐시할지는 이 값 × 한 프레임 호출 수로 정한다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Text/Localization/CultureInfo.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLocalizedTextBench )

using namespace sw;

namespace
{
    struct LocalizedTextBenchInternal
    {
        /** @brief 잴 때 부르는 횟수입니다. */
        static constexpr uint32 kCallCount = 100000;
    };
} // namespace

/**
 * @brief [LocalizedTextBenchTest] 에디터 문자열 하나(`EdFormat.Tests` — 복수형 인자 하나)를 `SW_LOCKEYFORMAT` 으로 한 번 포맷하는 비용과, 같은 원문을 `TextFormatter` 로만 포맷하는 비용(ns)입니다.
 */
SW_TEST_CASE( LocalizedTextBenchTest, FormatCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = LocalizedTextBenchInternal;
    size_t totalLength = 0; // 결과를 써서 최적화가 호출을 지우지 못하게 한다
    {
        const Stopwatch watch;
        for ( uint32 callIndex = 0; callIndex < Internal::kCallCount; ++callIndex )
        {
            const string text = SW_LOCKEYFORMAT( "EdFormat", "Tests", TextArgumentList().addInteger( "registryCount", static_cast<int64>( callIndex ) ) );
            totalLength += text.size();
        }
        SW_LOG_INFO_ID( "LocalizedTextBenchTest.FormatCost", "SW_LOCKEYFORMAT: %# ns per call", watch.getElapsed().toNanoseconds() / Internal::kCallCount );
    }
    {
        const Stopwatch watch;
        for ( uint32 callIndex = 0; callIndex < Internal::kCallCount; ++callIndex )
        {
            string text;
            (void)TextFormatter::format( "{registryCount, plural, one {# test} other {# tests}}", TextArgumentList().addInteger( "registryCount", static_cast<int64>( callIndex ) ),
                                         CultureInfo{}, text );
            totalLength += text.size();
        }
        SW_LOG_INFO_ID( "LocalizedTextBenchTest.FormatCost", "TextFormatter only: %# ns per call", watch.getElapsed().toNanoseconds() / Internal::kCallCount );
    }
    SW_EXPECT_TRUE( totalLength > 0 );
}

SW_TEST_FILE_END()
