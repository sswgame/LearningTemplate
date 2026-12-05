// AutomationHangWatchdogTest — 행 보고 글이 버퍼를 넘치면 잘린 JSON 대신 길이 0 을 낸다(nogpu).
#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationHangWatchdog.h"

#include "Framework/TestCaseRegistration.h"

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
    utf8                    arrLarge[kLargeCapacity]{};
    const uint32            length = AutomationHangPayload::format( payload, 1000, arrLarge, kLargeCapacity );
    SW_REQUIRE_TRUE( length > 0 );
    SW_EXPECT_TRUE( arrLarge[length - 1] == '\n' );

    static constexpr uint32 kSmallCapacity = 64;
    utf8                    arrSmall[kSmallCapacity]{};
    SW_EXPECT_EQUAL( 0u, AutomationHangPayload::format( payload, 1000, arrSmall, kSmallCapacity ) );
    SW_EXPECT_TRUE( arrSmall[0] == '\0' );
}
