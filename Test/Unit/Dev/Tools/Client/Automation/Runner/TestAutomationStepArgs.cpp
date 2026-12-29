#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationStepArgsUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/GlobalVariable/GlobalVariableManagerTestAccess.h"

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
    SW_REQUIRE_TRUE( GlobalVariableManagerTestAccess::registerVariable( manager, "gv_testStepArgsEnum", value, int32{ 1 }, "", "TestMode" ) );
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
        step._type = "Expect";
        step.setAttribute( "watch", "Test.Value" );
        step.setAttribute( pRule, "0.1" );
        const AutomationExpectParams                             params     = step.readValidatedProperties<AutomationExpectParams>();
        const expected<AutomationStepArgsUtil::NumberComparison> comparison = AutomationStepArgsUtil::parseNumberComparison( params, 0.0f );
        return comparison.has_value() && AutomationStepArgsUtil::matchesNumber( *comparison, value );
    };
    SW_EXPECT_TRUE( matches( "equals", 0.1 ) );
    SW_EXPECT_TRUE( matches( "atLeast", 0.1 ) );
    SW_EXPECT_TRUE( matches( "atMost", 0.1 ) );
    SW_EXPECT_FALSE( matches( "equals", 0.2 ) );
    // float32 칸의 값(0.1f)도 적은 수와 같다. 이웃한 float32 값은 다르다.
    SW_EXPECT_TRUE( matches( "equals", static_cast<float64>( 0.1f ) ) );
    SW_EXPECT_TRUE( matches( "atMost", static_cast<float64>( 0.1f ) ) );
    SW_EXPECT_FALSE( matches( "equals", static_cast<float64>( 0.1000001f ) ) );
}

/**
 * @brief [AutomationStepArgsTest] 감시 값 단계의 비교는 표의 속성 하나로 정한다. 검사와 실행이 이 종류로 가른다
 * @details 변이: 표의 차례가 `WatchRule` 과 어긋나면 `isOneOf` 가 다른 종류로 읽히고, 둘을 적은 단계를 받으면 실행이 앞쪽 하나만 본다.
 */
SW_TEST_CASE( AutomationStepArgsTest, WatchComparisonIsExactlyOneTableAttribute )
{
    using Rule      = AutomationStepArgsUtil::WatchRule;
    const auto find = []( std::initializer_list<NamedText> listRule )
    {
        AutomationStep step{};
        step._type = "Expect";
        step.setAttribute( "watch", "Test.Value" );
        for ( const NamedText& attribute : listRule )
        {
            step.setAttribute( attribute._name, attribute._value );
        }
        const AutomationExpectParams                            params = step.readValidatedProperties<AutomationExpectParams>();
        const expected<AutomationStepArgsUtil::WatchComparison> found  = AutomationStepArgsUtil::findWatchComparison( params );
        return found.has_value() ? optional<pair<Rule, string>>{
                                       pair<Rule, string>{ found->_rule, *found->_pOperand }
        }
                                 : nullopt;
    };
    SW_EXPECT_TRUE( ( find( {
                          NamedText{ "isOneOf", "A,B" }
    } ) == pair<Rule, string>{ Rule::IsOneOf, "A,B" } ) );
    SW_EXPECT_TRUE( ( find( {
                          NamedText{  "increaseBy",      "3"},
                          NamedText{"increaseFrom", "frames"}
    } ) == pair<Rule, string>{ Rule::IncreaseBy, "3" } ) );
    SW_EXPECT_FALSE( find( {} ).has_value() );
    SW_EXPECT_FALSE( find( {
                               NamedText{    "is", "A"},
                               NamedText{"equals", "1"}
    } )
                         .has_value() );
    SW_EXPECT_TRUE( AutomationStepArgsUtil::isTextComparison( Rule::SameAs ) );
    SW_EXPECT_FALSE( AutomationStepArgsUtil::isTextComparison( Rule::OppositeOf ) );
}

/**
 * @brief [AutomationStepArgsTest] 수 비교인지와 실패 글 머리는 비교 목록의 칸이다 — `atLeast` 의 글 머리는 `>=` 이고, `is` · `oppositeOf` 는 수 비교가 아니다
 * @details 변이: 목록의 실패 글 머리 칸이 한 줄 밀리면 `atLeast` 의 실패 글이 `near 5` 로 나오고, 수 비교가 아닌 종류를 받으면 기억한 이름을 수로 읽다 "must be a number" 로 진다.
 */
SW_TEST_CASE( AutomationStepArgsTest, NumberComparisonTypesComeFromTheRuleList )
{
    const auto parse = []( const utf8* pRule )
    {
        AutomationStep step{};
        step._type = "Expect";
        step.setAttribute( "watch", "Test.Value" );
        step.setAttribute( pRule, "5" );
        const AutomationExpectParams params = step.readValidatedProperties<AutomationExpectParams>();
        return AutomationStepArgsUtil::parseNumberComparison( params, 0.0f );
    };
    const expected<AutomationStepArgsUtil::NumberComparison> atLeast = parse( "atLeast" );
    SW_REQUIRE_TRUE( atLeast.has_value() );
    string rule;
    AutomationStepArgsUtil::writeNumberRule( *atLeast, rule );
    SW_EXPECT_EQUAL( string( ">= 5" ), rule );
    SW_EXPECT_TRUE( parse( "near" ).has_value() );
    SW_EXPECT_FALSE( parse( "is" ).has_value() );
    SW_EXPECT_FALSE( parse( "oppositeOf" ).has_value() );
}

SW_TEST_FILE_END()
