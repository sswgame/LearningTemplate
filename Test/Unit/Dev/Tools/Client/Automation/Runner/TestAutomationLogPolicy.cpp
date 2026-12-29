#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationEvaluator.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"

#include "Framework/LogCheck.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAutomationLogPolicy )

using namespace sw;

namespace
{
    struct AutomationLogPolicyTestUtil
    {
        /** @brief 에디터 콘솔이 묻는 것과 같은 질의 — 경고 줄 하나가 시나리오 선언(`Declared`)인가. */
        static bool isDeclared( const AutomationLogPolicy& policy, string_view id )
        {
            return policy.classify( LogLevel::Warning, id ) == LogCheckResult::Declared;
        }

        /** @brief 시나리오 글을 읽어 판정에 올립니다. */
        static void prepare( AutomationLogPolicy& policy, string_view xmlText )
        {
            AutomationScenario scenario;
            SW_REQUIRE_TRUE( scenario.parse( xmlText, "test.scenario.xml" ).has_value() );
            policy.prepare( scenario );
        }
    };
} // namespace

// `<ExpectLog id>` 는 선언이고 `count="0"` 은 "없어야 한다" 는 단언이라 선언이 아니다. `<AllowLog>` 는 허용이지 기대가 아니다(콘솔은 경고색 그대로).
SW_TEST_CASE( AutomationLogPolicyTest, ExpectLogDeclaresButZeroCountAndAllowDoNot )
{
    using Util = AutomationLogPolicyTestUtil;
    AutomationLogPolicy policy;
    Util::prepare( policy, "<Scenario name=\"test.log\"><AllowLog id=\"Test.Allowed\" reason=\"test\"/><ExpectLog id=\"Test.Declared\" count=\"1\"/>"
                           "<ExpectLog id=\"Test.Absent\" count=\"0\"/><Pass/></Scenario>" );
    SW_EXPECT_TRUE( Util::isDeclared( policy, "Test.Declared" ) );
    SW_EXPECT_FALSE( Util::isDeclared( policy, "Test.Absent" ) );
    SW_EXPECT_FALSE( Util::isDeclared( policy, "Test.Allowed" ) );
    SW_EXPECT_TRUE( policy.classify( LogLevel::Warning, "Test.Allowed" ) == LogCheckResult::Allowed );
    SW_EXPECT_TRUE( policy.classify( LogLevel::Info, "Test.Declared" ) == LogCheckResult::NotChecked ); // 게이트가 보지 않는 수준은 흐리게 할 것도 없다
    SW_EXPECT_FALSE( Util::isDeclared( policy, "" ) );                                                               // id 없는 줄은 선언할 수 없다
    SW_EXPECT_TRUE( policy.classify( LogLevel::Error, "" ) == LogCheckResult::MissingID );
    SW_EXPECT_TRUE( policy.classify( LogLevel::Error, "Test.Unknown" ) == LogCheckResult::NotAllowed );
}

// 본문이 `[Scenario]` 로 시작해도 면제가 아니다 — 선언하지 않은 id 의 줄은 진다. 실행기가 선언한 id(근접 골든)만 통과다.
SW_TEST_CASE( AutomationLogPolicyTest, RunnerPrefixDoesNotExemptALine )
{
    using Util = AutomationLogPolicyTestUtil;
    AutomationLogPolicy policy;
    Util::prepare( policy, "<Scenario name=\"test.prefix\"><Pass/></Scenario>" );
    AutomationLogCheckResult result;
    policy.evaluate( LogLevel::Error, "Test.ModuleError", "[Scenario] a module error that borrows the runner prefix", result );
    SW_EXPECT_EQUAL( 1u, result._notAllowedCount );
    policy.evaluate( LogLevel::Warning, "Automation.GoldenNearLimit", "[Scenario] golden near its limit", result );
    SW_EXPECT_EQUAL( size_t{ 1 }, result._listUnhandled.size() );
}

// 단위 테스트 케이스(`TestRunner`)와 시나리오가 부르는 판정 하나 — 케이스는 허용 목록이 없어 선언 아니면 실패다.
SW_TEST_CASE( AutomationLogPolicyTest, LogGateIsSharedWithUnitTests )
{
    static_assert( LogCheck::classify( LogLevel::Info, "A.b", false, false ) == LogCheckResult::NotChecked );
    static_assert( LogCheck::classify( LogLevel::Warning, "A.b", true, false ) == LogCheckResult::Declared );
    static_assert( LogCheck::isFailure( LogCheck::classify( LogLevel::Warning, "", false, true ) ) ); // id 없는 줄은 허용할 수 없다
    static_assert( LogCheck::isFailure( LogCheck::classify( LogLevel::Error, "A.b", false, false ) ) );
    SW_EXPECT_FALSE( LogCheck::isFailure( LogCheck::classify( LogLevel::Error, "A.b", false, true ) ) ); // 시나리오의 `<AllowLog>`
}

// 단계가 바뀌면(다음 시나리오의 `prepare`) 앞 단계의 선언은 거짓이다. 단계의 판정이 사라져도 선언은 지워진다 — 세션이 든 한 벌을 판정이 빌린다.
SW_TEST_CASE( AutomationLogPolicyTest, NextStageAndEndedEvaluationDropDeclarations )
{
    using Util                                 = AutomationLogPolicyTestUtil;
    const shared_ptr<AutomationLogPolicy> pLog = make_shared<AutomationLogPolicy>();
    Util::prepare( *pLog, "<Scenario name=\"test.first\"><ExpectLog id=\"Test.First\" count=\"1\"/><Pass/></Scenario>" );
    SW_EXPECT_TRUE( Util::isDeclared( *pLog, "Test.First" ) );

    Util::prepare( *pLog, "<Scenario name=\"test.second\"><ExpectLog id=\"Test.Second\" atLeast=\"1\"/><Pass/></Scenario>" );
    SW_EXPECT_FALSE( Util::isDeclared( *pLog, "Test.First" ) );
    SW_EXPECT_TRUE( Util::isDeclared( *pLog, "Test.Second" ) );

    {
        AutomationEvaluator evaluator{ pLog };
        SW_EXPECT_TRUE( Util::isDeclared( *pLog, "Test.Second" ) );
    }
    SW_EXPECT_FALSE( Util::isDeclared( *pLog, "Test.Second" ) );
}

SW_TEST_FILE_END()
