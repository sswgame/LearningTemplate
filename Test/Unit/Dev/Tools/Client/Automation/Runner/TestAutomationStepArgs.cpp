#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"

#include "Engine/Automation/Watch/AutomationWatchValue.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationStepArgs )

using namespace sw;

namespace
{
    /** @brief 열거 변수 칸의 형식입니다. 이름(`TestMode`)은 등록 때 주고 글 파서는 테스트가 건다. */
    enum class TestMode : int32
    {
    };
} // namespace

/** @brief [AutomationStepArgsTest] 열거형 변수는 열거자 이름으로 견준다 — 명령줄이 이름만 받으므로 `<Launch>` 의 이름 값이 "다르다" 로 읽히면 기동을 멈췄다(Scenario.hub.desktop.devicelost) */
SW_TEST_CASE( AutomationStepArgsTest, EnumVariableComparesByEnumeratorName )
{
    GlobalVariableManager manager;
    GlobalValue<TestMode> value{ static_cast<TestMode>( 1 ) }; // First
    SW_REQUIRE_TRUE( manager.registerVariable( "gv_testStepArgsEnum", value, int32{ 1 }, "", "TestMode" ) );
    // 엔진의 이름표(`EnumInfo::tryParseText`)처럼 열거자 이름과 열거자인 숫자를 받는다.
    manager.setEnumTextParser( SW_DELEGATE_LAMBDA( GlobalVariableEnumTextParser, []( string_view enumType, string_view text, int64& outValue ) -> bool
    {
        if ( enumType != "TestMode" )
            return false;
        if ( text == "First" || text == "1" )
            outValue = 1;
        else if ( text == "Second" || text == "2" )
            outValue = 2;
        else
            return false;
        return true;
    } ) );
    const GlobalVariableInfo* pInfo = manager.findVariable( "gv_testStepArgsEnum" );
    SW_REQUIRE_TRUE( pInfo != nullptr );

    bool bMatched = false;
    SW_EXPECT_TRUE( AutomationStepArgsUtil::compareVariable( *pInfo, "First", 0.0f, bMatched ) );
    SW_EXPECT_TRUE( bMatched );
    SW_EXPECT_TRUE( AutomationStepArgsUtil::compareVariable( *pInfo, "Second", 0.0f, bMatched ) );
    SW_EXPECT_FALSE( bMatched );
    SW_EXPECT_TRUE( AutomationStepArgsUtil::compareVariable( *pInfo, "1", 0.0f, bMatched ) );
    SW_EXPECT_TRUE( bMatched );
    SW_EXPECT_FALSE( AutomationStepArgsUtil::compareVariable( *pInfo, "Bogus", 0.0f, bMatched ) );
    SW_EXPECT_FALSE( AutomationStepArgsUtil::compareVariable( *pInfo, "7", 0.0f, bMatched ) ); // 열거자가 아닌 숫자는 읽지 못한 기대값이다
}

/** @brief [AutomationStepArgsTest] 수를 글로 적을 때 지수의 0 을 지우지 않는다 — `<Record>` · `is` 비교 · 보고가 읽는 글이다 */
SW_TEST_CASE( AutomationStepArgsTest, NumbersKeepTheirExponent )
{
    const auto text = []( float64 number )
    {
        AutomationWatchValue value;
        value.setNumber( number );
        return AutomationStepArgsUtil::makeValueText( value );
    };
    SW_EXPECT_EQUAL( string( "1" ), text( 1.0 ) );
    SW_EXPECT_EQUAL( string( "10" ), text( 10.0 ) );
    SW_EXPECT_EQUAL( string( "0.5" ), text( 0.5 ) );
    SW_EXPECT_EQUAL( string( "1.5e-10" ), text( 1.5e-10 ) );
    SW_EXPECT_EQUAL( string( "1.5e+20" ), text( 1.5e20 ) );
}

/**
 * @brief [AutomationStepArgsTest] 수 비교의 기대값은 감시 값과 같은 float64 로 읽는다 — `equals="0.1"` 은 0.1 과 같고 `atMost="0.1"` 의 경계도 0.1 을 받는다
 * @details 변이: 기대값을 float32 로 읽으면 0.1f 를 넓힌 0.10000000149… 와 견줘 `equals` 가 진다.
 */
SW_TEST_CASE( AutomationStepArgsTest, NumberComparisonReadsTheExpectedValueAsDouble )
{
    const auto matches = []( const utf8* pRule, float64 value )
    {
        AutomationStep step{};
        step._kind = "Expect";
        step._listAttribute.push_back( AutomationAttribute{ "watch", "Test.Value" } );
        step._listAttribute.push_back( AutomationAttribute{ pRule, "0.1" } );
        const expected<AutomationStepArgsUtil::NumberComparison> comparison = AutomationStepArgsUtil::parseNumberComparison( step, 0.0f );
        string                                                   rule;
        return comparison.has_value() && AutomationStepArgsUtil::matchesNumber( *comparison, value, rule );
    };
    SW_EXPECT_TRUE( matches( "equals", 0.1 ) );
    SW_EXPECT_TRUE( matches( "atLeast", 0.1 ) );
    SW_EXPECT_TRUE( matches( "atMost", 0.1 ) );
    SW_EXPECT_FALSE( matches( "equals", 0.2 ) );
}

SW_TEST_FILE_END()
