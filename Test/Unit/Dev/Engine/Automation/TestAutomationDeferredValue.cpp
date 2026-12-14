#include "pch.h"

#include "Dev/Engine/Automation/AutomationDeferredValue.h"

#include "Framework/TestCaseRegistration.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAutomationDeferredValue )

using namespace sw;

// NaN 은 상한 비교(`value > limit`)가 늘 거짓이라 Ready 로 두면 `<Pass/>` 의 미룬 판정이 통과로 읽는다. 유한하지 않은 값은 잰 값이 아니다.
SW_TEST_CASE( AutomationDeferredValueTest, NonFiniteValueIsMissing )
{
    float64 value = -1.0;

    AutomationDeferredValue measured;
    measured.publish( 0.25 );
    SW_EXPECT_TRUE( measured.findValue( value ) == AutomationDeferredValue::State::Ready );
    SW_EXPECT_EQUAL( 0.25, value );

    AutomationDeferredValue notANumber;
    notANumber.publish( std::numeric_limits<float64>::quiet_NaN() );
    SW_EXPECT_TRUE( notANumber.findValue( value ) == AutomationDeferredValue::State::Missing );

    AutomationDeferredValue infinite;
    infinite.publish( std::numeric_limits<float64>::infinity() );
    SW_EXPECT_TRUE( infinite.findValue( value ) == AutomationDeferredValue::State::Missing );
}

SW_TEST_FILE_END()
