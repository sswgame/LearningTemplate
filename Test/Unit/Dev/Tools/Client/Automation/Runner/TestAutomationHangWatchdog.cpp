// AutomationHangWatchdogTest — 행 보고 글이 버퍼를 넘치면 잘린 JSON 대신 길이 0 을 낸다. 잠든 감시 스레드는 멈춤이 깨운다(nogpu).
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationHangWatchdog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationHangWatchdog )

using namespace sw;

/**
 * @brief [AutomationHangWatchdogTest] 버퍼가 넉넉하면 줄바꿈으로 끝나는 보고를 쓰고, 모자라면 0 을 내고 빈 글로 둔다
 * @details 변이: 넘쳤을 때 쓴 길이를 그대로 돌려주면 작은 버퍼 쪽 기대가 진다(잘린 JSON 이 행 보고 파일로 남던 모양).
 */
SW_TEST_CASE( AutomationHangWatchdogTest, OverflowWritesNoTruncatedReport )
{
    AutomationHangPayload payload;
    AutomationHangPayload::assign( payload._scenario, AutomationHangPayload::kScenarioBytes, "test.hang" );
    AutomationHangPayload::assign( payload._lastStep, AutomationHangPayload::kLastStepBytes, "<WaitUntil> at line 3" );

    static constexpr uint32 kLargeCapacity = 8192;
    utf8                    largeArray[kLargeCapacity]{};
    const uint32            length = AutomationHangPayload::format( payload, "TimedOut", "Hang", 1000, largeArray, kLargeCapacity );
    SW_REQUIRE_TRUE( length > 0 );
    SW_EXPECT_TRUE( largeArray[length - 1] == '\n' );

    static constexpr uint32 kSmallCapacity = 64;
    utf8                    smallArray[kSmallCapacity]{};
    SW_EXPECT_EQUAL( 0u, AutomationHangPayload::format( payload, "TimedOut", "Hang", 1000, smallArray, kSmallCapacity ) );
    SW_EXPECT_TRUE( smallArray[0] == '\0' );
}

/**
 * @brief [AutomationHangWatchdogTest] 시한까지 잠든 감시 스레드를 `stop` 이 깨워 합류한다
 * @details 시한은 한 시간이라 감시 스레드는 그때까지 잠든다. `stop` 이 먼저 오면 상태 워드가 달라 잠들지 않고, 잠든 뒤에 오면 깨움으로 돌아온다.
 *          변이: 상태를 보지 않고 시한만큼 자면(또는 `stop` 이 깨우지 않으면) 합류가 한 시간 서서 케이스 시한에 진다.
 */
SW_TEST_CASE( AutomationHangWatchdogTest, StopWakesTheSleepingWatchThread )
{
    AutomationHangWatchdog           watchdog;
    AutomationHangWatchdog::Settings settings;
    settings._start = MonotonicClock::now();
    settings._limit = Duration::fromSeconds( constant::time::kSecondsPerHour );
    watchdog.start( settings );
    SW_EXPECT_TRUE( watchdog.isRunning() );
    SW_EXPECT_FALSE( watchdog.stop() ); // 행으로 처리하지 않았다
    SW_EXPECT_FALSE( watchdog.isRunning() );
}

SW_TEST_FILE_END()
