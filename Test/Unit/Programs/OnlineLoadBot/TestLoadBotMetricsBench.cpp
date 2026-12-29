/**
 * @file TestLoadBotMetricsBench.cpp
 * @brief 부하 봇 지표의 요약 비용(표본 10 만 · 100 만)과 실행기 한 틱의 비용(봇 1 천 · 1 만)입니다. 시간 문턱은 두지 않고 값을 로그(`LoadBotMetricsBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `OnlineLoadBot -test -test-run-disabled -test-filter=LoadBotMetricsBenchTest.*` 5 번, 줄마다 중앙값.
 *          지표는 표본을 모두 들고 요약 때 동작마다 복사해 정렬한다(`LoadBotMetrics::summarize`). 요약은 지금 실행 끝에 표 한 번 · JSON 한 번이다 —
 *          이 값이 실행 길이에 견줘 커지면 고정 버킷 히스토그램으로 바꿀 근거다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Programs/OnlineLoadBot/LoadBot.h"
#include "Programs/OnlineLoadBot/LoadBotMetrics.h"
#include "Programs/OnlineLoadBot/LoadBotRunner.h"
#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Programs/OnlineLoadBot/LoadBotMetricsTestAccess.h"
#include "Unit/Programs/OnlineLoadBot/LoadBotScenarioTestAccess.h"

SW_TEST_FILE_BEGIN( TestLoadBotMetricsBench )

using namespace sw;

namespace
{
    struct LoadBotMetricsBenchInternal
    {
        static constexpr LoadBotAction kArrAction[] = { LoadBotAction::Login, LoadBotAction::ChatSend, LoadBotAction::EconomyWallet, LoadBotAction::Logout };
        static constexpr uint32        kActionCount = static_cast<uint32>( SW_COUNT_OF( kArrAction ) );
        static constexpr uint32        kLatencyStep = 7919;   ///< 소수 — 표본이 정렬된 차례로 들어가지 않게 섞는다(실행마다 같은 입력)
        static constexpr uint32        kLatencySpan = 100000; ///< 지연 범위(마이크로초)

        /** @brief 표본 @p sampleCount 개를 네 동작에 고르게 넣고 요약 · 표 만들기 시간을 로그로 남깁니다. 요약 줄 수를 돌려줍니다. */
        static size_t measureSummary( uint32 sampleCount )
        {
            LoadBotMetrics metrics;
            for ( uint32 index = 0; index < sampleCount; ++index )
            {
                const int64 latencyMicros = static_cast<int64>( ( static_cast<uint64>( index ) * kLatencyStep ) % kLatencySpan );
                metrics.recordLatency( kArrAction[index % kActionCount], Duration::fromMicroseconds( latencyMicros ), "" );
            }
            vector<LoadBotActionSummary> listSummary;
            const Stopwatch              summarizeWatch;
            LoadBotMetricsTestAccess::summarize( metrics, listSummary );
            const int64     summarizeMicros = summarizeWatch.getElapsed().toMicroseconds();
            const Stopwatch tableWatch;
            const string    table = metrics.formatTable( Duration::fromSeconds( 60 ) );
            SW_LOG_INFO_ID( "LoadBotMetricsBenchTest.SummaryCost", "%# samples: summarize %# us / formatTable %# us (rows %#, table %# bytes)", sampleCount, summarizeMicros,
                            tableWatch.getElapsed().toMicroseconds(), listSummary.size(), table.size() );
            return listSummary.size();
        }

        /** @brief 봇 @p botCount 개를 한 번에 띄우는 틱과 그 뒤 한 틱의 시간을 로그로 남깁니다(서버가 없는 주소라 봇은 연결하지 못한다). 띄운 봇 수를 돌려줍니다. */
        static int32 measureRunnerUpdate( int32 botCount )
        {
            expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
                R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 60 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ { "_action": "logout" } ] })" );
            if ( scenario.has_value() == false )
                return 0;
            scenario->_botCount = botCount;
            ManualClock       clock{ MonotonicMilliseconds{ 0 } };
            LoadBotRunnerDesc settings;
            settings._serverAddress = NetAddress::makeLoopback( 1 );
            settings._pClock        = &clock;
            LoopbackStreamNetwork        network;
            unique_ptr<IStreamTransport> transport = network.createTransport();
            LoadBotRunner                runner;
            if ( runner.initialize( transport.get(), *scenario, settings ).has_value() == false )
                return 0;

            const Stopwatch launchWatch;
            (void)runner.update(); // 늘리는 시간이 0 이라 첫 틱이 모두 띄운다
            const int64 launchMicros = launchWatch.getElapsed().toMicroseconds();
            clock.setMilliseconds( MonotonicMilliseconds{ 1 } );
            const Stopwatch tickWatch;
            (void)runner.update();
            SW_LOG_INFO_ID( "LoadBotMetricsBenchTest.RunnerUpdateCost", "%# bots: launch tick %# us / next tick %# us", botCount, launchMicros, tickWatch.getElapsed().toMicroseconds() );
            const int32 runnerBotCount = runner.getBotCount();
            runner.shutdown();
            return runnerBotCount;
        }
    };
} // namespace

/** @brief [LoadBotMetricsBenchTest] 표본 10 만 · 100 만의 `summarize` · `formatTable` 비용입니다(동작 넷에 고르게). */
SW_TEST_CASE( LoadBotMetricsBenchTest, SummaryCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 -test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = LoadBotMetricsBenchInternal;
    SW_EXPECT_EQUAL( static_cast<size_t>( Internal::kActionCount ), Internal::measureSummary( 100000 ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( Internal::kActionCount ), Internal::measureSummary( 1000000 ) );
}

/** @brief [LoadBotMetricsBenchTest] 봇 1 천 · 1 만을 든 실행기의 띄우는 틱과 그 뒤 한 틱의 비용입니다(`LoadBotRunner::update` 는 틱마다 띄운 봇을 모두 본다). */
SW_TEST_CASE( LoadBotMetricsBenchTest, RunnerUpdateCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 -test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = LoadBotMetricsBenchInternal;
    SW_EXPECT_EQUAL( 1000, Internal::measureRunnerUpdate( 1000 ) );
    SW_EXPECT_EQUAL( 10000, Internal::measureRunnerUpdate( 10000 ) );
}

SW_TEST_FILE_END()
