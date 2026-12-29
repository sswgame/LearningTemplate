// AutomationRunResultTest — 판정 값 하나(결과 · 실패 종류 · 까닭 한 줄)가 끝 줄 · 체인 줄 · 부모 요약 · 끝 줄(`SCENARIO_RESULT=`)을 모두 짓는다(nogpu).
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationExitCodeUtil.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationPerBackend.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationScenarioChain.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Client/Automation/Runner/AutomationPerBackendTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAutomationRunResult )

using namespace sw;

namespace
{
    /** @struct AutomationScenarioChainTestAccess @brief `AutomationScenarioChain` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AutomationScenarioChainTestAccess
    {
        static constexpr const utf8* kRepeatedFailureLineField = "_repeatedFailureLine";
        static constexpr const utf8* kRemovePassedStages = "removePassedStages";

        static const string&  getRepeatedFailureLine( const AutomationScenarioChain& self ) { return test::ReflectedFieldRead::readReference<string>( self, kRepeatedFailureLineField ); }
        static vector<string> removePassedStages( const vector<string>& listPath, const vector<string>& listPassed, vector<string>& outListRemoved ) { return test::ReflectedMethod<vector<string>( const vector<string>&, const vector<string>&, vector<string>& )>::callStatic<AutomationScenarioChain>( kRemovePassedStages, listPath, listPassed, outListRemoved ); }
    };
} // namespace

/**
 * @brief [AutomationRunResultTest] 통과로 끝맺었는데 실패 줄이 있으면 첫 실패 줄이 까닭이다 — 끝 단계 이름(`<Pass/>`)이 까닭으로 남지 않는다
 * @details 예전 끝 줄: `Failed X at frame 5: <Pass/>` — 결과와 까닭이 따로 든 두 변수였다.
 */
SW_TEST_CASE( AutomationRunResultTest, PassWithRecordedFailuresTakesTheFirstFailureAsReason )
{
    const AutomationRunResult runResult = AutomationRunResult::passed().concludeWithFailures( "frame 5 <Expect> #3: Game.Score == 1, got 2", AutomationFailureType::Assertion );
    SW_EXPECT_TRUE( runResult.getResult() == AutomationResult::Failed );
    SW_EXPECT_TRUE( runResult.isFailure() );
    SW_EXPECT_EQUAL( string( "frame 5 <Expect> #3: Game.Score == 1, got 2" ), runResult.getReason() );
    SW_EXPECT_EQUAL( string( "Assertion - frame 5 <Expect> #3: Game.Score == 1, got 2" ), runResult.describe() );
    SW_EXPECT_FALSE( StringUtil::contains( runResult.describe(), "<Pass/>" ) );

    // 실패 줄이 없는 통과는 그대로, 이미 진 판정은 첫 까닭을 지킨다.
    SW_EXPECT_TRUE( AutomationRunResult::passed().concludeWithFailures( {}, AutomationFailureType::Assertion ).getResult() == AutomationResult::Passed );
    const AutomationRunResult loadError = AutomationRunResult::failed( AutomationFailureType::LoadError, "unknown step", "<Bogus> #1" ).concludeWithFailures( "later", AutomationFailureType::Assertion );
    SW_EXPECT_EQUAL( string( "unknown step" ), loadError.getReason() );
    SW_EXPECT_EQUAL( string( "<Bogus> #1" ), loadError.getStepLocation() );
}

/** @brief [AutomationRunResultTest] 종류가 결과(종료 코드의 단위)를 정한다 — 읽기 오류 · 처리하지 않은 로그 · 시한은 제 결과, 골든 · 기준 없음 · 단언은 Failed */
SW_TEST_CASE( AutomationRunResultTest, TypeDecidesTheResult )
{
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::LoadError, "x", {} ).getResult() == AutomationResult::LoadError );
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::UnhandledLog, "x", {} ).getResult() == AutomationResult::UnhandledLog );
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::WaitTimeout, "x", {} ).getResult() == AutomationResult::TimedOut );
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::Hang, "x", {} ).getResult() == AutomationResult::TimedOut );
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::GoldenMismatch, "x", {} ).getResult() == AutomationResult::Failed );
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::MissingBaseline, "x", {} ).getResult() == AutomationResult::Failed );
    SW_EXPECT_TRUE( AutomationRunResult::skipped( "no window manager", true ).isSkippedByBuild() );
    SW_EXPECT_FALSE( AutomationRunResult::skipped( "no window manager", false ).isFailure() );
    SW_EXPECT_EQUAL( string( "two lines one line" ), AutomationRunResult::skipped( "two lines\none line", false ).describe() ); // 끝 줄은 한 줄이다
}

/** @brief [AutomationRunResultTest] 처리하지 않은 로그만 남은 통과는 `UnhandledLog` 이고 까닭은 첫 줄과 남은 수다 */
SW_TEST_CASE( AutomationRunResultTest, UnhandledLogsBecomeTheReason )
{
    const vector<string>      listLine{ "[Warning] (id=Shadow.AtlasFull) atlas full", "[Warning] (id=Shadow.AtlasFull) atlas full", "[Error] (id=X.Y) z" };
    const AutomationRunResult runResult = AutomationRunResult::passed().concludeWithUnhandledLogs( listLine );
    SW_EXPECT_TRUE( runResult.getResult() == AutomationResult::UnhandledLog );
    SW_EXPECT_EQUAL( string( "UnhandledLog - [Warning] (id=Shadow.AtlasFull) atlas full (+2)" ), runResult.describe() );
    // 이미 진 판정은 바꾸지 않는다 — 원인은 단언이다.
    SW_EXPECT_TRUE( AutomationRunResult::failed( AutomationFailureType::Assertion, "x", {} ).concludeWithUnhandledLogs( listLine ).getFailureType() == AutomationFailureType::Assertion );
}

/**
 * @brief [AutomationRunResultTest] 체인 줄은 앞머리(`chain stage i/n <결과> (<이름>)`)를 지키고 `: <종류> - <까닭>` 을 붙인다. 진 단계는 체인 끝 표에 남는다
 * @details 앞머리는 `linux_verify.py` 의 정규식이 읽는다. `: <Pass/>` 로 끝나는 실패 줄은 없다(합격 문턱).
 */
SW_TEST_CASE( AutomationRunResultTest, ChainStageLineCarriesTheResult )
{
    AutomationScenarioChain chain;
    chain.begin( { "game/a.scenario.xml", "game/b.scenario.xml", "game/c.scenario.xml" }, ScenarioFailurePolicy::StopAtFailure, 3 );
    SW_EXPECT_TRUE( chain.onStageEnded( AutomationRunResult::passed(), "game.a" ) );
    SW_EXPECT_EQUAL( string( "chain stage 1/3 Passed (game.a)" ), chain.describeStageEnd( 0, AutomationRunResult::passed(), "game.a" ) );
    const AutomationRunResult failed = AutomationRunResult::passed().concludeWithFailures( "frame 9 <ExpectImage> #4: differs from its golden: 2.1%", AutomationFailureType::GoldenMismatch );
    SW_EXPECT_FALSE( chain.onStageEnded( failed, "game.b" ) ); // 첫 실패에서 멈춘다
    const string line = chain.describeStageEnd( 1, failed, "game.b" );
    SW_EXPECT_EQUAL( string( "chain stage 2/3 Failed (game.b): GoldenMismatch - frame 9 <ExpectImage> #4: differs from its golden: 2.1% - 1 later stage(s) skipped" ), line );
    SW_EXPECT_FALSE( StringUtil::endsWith( line, ": <Pass/>" ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( chain.describeFailedStages().size() ) );
    SW_EXPECT_EQUAL( string( "2/3 game.b: GoldenMismatch - frame 9 <ExpectImage> #4: differs from its golden: 2.1%" ), chain.describeFailedStages()[0] );
    SW_EXPECT_TRUE( chain.getFinalResult() == AutomationResult::Failed );
}

/**
 * @brief [AutomationRunResultTest] `keepGoing` 체인도 같은 대기 실패(종류 + 반복 열쇠)가 한도만큼 나오면 멈추고 끝 표에 `RepeatedFailure` 줄을 남긴다 — 다른 열쇠 · 열쇠 없는 실패는 세지 않는다
 * @details 변이: 열쇠를 세지 않으면 넷째 단계로 넘어가 셋째 단언이 진다. 종류를 열쇠에 넣지 않으면 시한 · 정지가 한데 세여 둘째 단언이 진다.
 */
SW_TEST_CASE( AutomationRunResultTest, RepeatedWaitFailureStopsTheChain )
{
    AutomationScenarioChain chain;
    chain.begin( { "a", "b", "c", "d", "e", "f" }, ScenarioFailurePolicy::KeepGoing, 2 );
    const AutomationRunResult stalled   = AutomationRunResult::failed( AutomationFailureType::WaitStalled, "no progress", "<Screenshot> #2" ).withRepeatKey( "Screenshot RenderTemporalAccumulation" );
    const AutomationRunResult timedOut  = AutomationRunResult::failed( AutomationFailureType::WaitTimeout, "too long", "<Screenshot> #2" ).withRepeatKey( "Screenshot RenderTemporalAccumulation" );
    const AutomationRunResult assertion = AutomationRunResult::failed( AutomationFailureType::Assertion, "x", "<Expect> #1" );
    SW_EXPECT_TRUE( chain.onStageEnded( stalled, "a" ) );
    SW_EXPECT_TRUE( chain.onStageEnded( timedOut, "b" ) );  // 종류가 다르다
    SW_EXPECT_TRUE( chain.onStageEnded( assertion, "c" ) ); // 열쇠가 없다 — 대기의 포기가 아니다
    SW_EXPECT_FALSE( chain.onStageEnded( stalled, "d" ) );
    SW_EXPECT_EQUAL( string( "RepeatedFailure - WaitStalled Screenshot RenderTemporalAccumulation x2" ), AutomationScenarioChainTestAccess::getRepeatedFailureLine( chain ) );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( chain.getSkippedStageCount() ) );
    SW_EXPECT_TRUE( StringUtil::endsWith( chain.describeFailedStages().back(), "- chain stopped" ) );
    SW_EXPECT_TRUE( StringUtil::contains( chain.describeStageEnd( 3, stalled, "d" ), "RepeatedFailure" ) );
}

/**
 * @brief [AutomationRunResultTest] 되풀이한 단계는 지금 단계 바로 뒤에 끼어 다음 시나리오보다 먼저 돌고, 끝난 체인에는 끼지 않는다
 * @details 부하 시나리오가 규모마다 한 단계를 쓴다. 변이: 목록 끝에 붙이면 둘째 단계의 경로가 `b` 라 진다.
 */
SW_TEST_CASE( AutomationRunResultTest, RepeatedStageRunsBeforeTheNextScenario )
{
    AutomationScenarioChain chain;
    chain.begin( { "a", "b" }, ScenarioFailurePolicy::KeepGoing, 2 );
    chain.repeatCurrentStage( 0 );
    SW_EXPECT_EQUAL( size_t{ 2 }, chain.getStageCount() );
    chain.repeatCurrentStage( 2 );
    SW_EXPECT_EQUAL( size_t{ 4 }, chain.getStageCount() );
    for ( const utf8* pExpected : { "a", "a", "a" } )
    {
        SW_EXPECT_EQUAL( string( pExpected ), chain.getCurrentPath() );
        SW_EXPECT_TRUE( chain.onStageEnded( AutomationRunResult::passed(), pExpected ) );
    }
    SW_EXPECT_EQUAL( string( "b" ), chain.getCurrentPath() );
    SW_EXPECT_FALSE( chain.onStageEnded( AutomationRunResult::passed(), "b" ) );
    chain.repeatCurrentStage( 1 );
    SW_EXPECT_EQUAL( size_t{ 4 }, chain.getStageCount() );
    SW_EXPECT_TRUE( chain.getFinalResult() == AutomationResult::Passed );
}

/**
 * @brief [AutomationRunResultTest] 창을 닫아 통과한 마지막 단계는 `keepGoing` 체인의 앞 실패를 덮지 않고, 단계가 남은 채 닫히면 진 단계가 없어도 실패다
 */
SW_TEST_CASE( AutomationRunResultTest, WindowCloseKeepsTheChainResult )
{
    const AutomationRunResult assertion = AutomationRunResult::failed( AutomationFailureType::Assertion, "x", "<Expect> #1" );

    AutomationScenarioChain failedBefore;
    failedBefore.begin( { "a", "b" }, ScenarioFailurePolicy::KeepGoing, 2 );
    SW_REQUIRE_TRUE( failedBefore.onStageEnded( assertion, "a" ) );
    SW_EXPECT_FALSE( failedBefore.onWindowClosed( AutomationRunResult::passed(), "b" ) );
    SW_EXPECT_TRUE( failedBefore.getFinalResult() == AutomationResult::Failed );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( failedBefore.getSkippedStageCount() ) );

    AutomationScenarioChain closedEarly;
    closedEarly.begin( { "a", "b", "c" }, ScenarioFailurePolicy::StopAtFailure, 2 );
    SW_EXPECT_TRUE( closedEarly.onWindowClosed( AutomationRunResult::passed(), "a" ) );
    SW_EXPECT_TRUE( closedEarly.getFinalResult() == AutomationResult::Failed );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( closedEarly.getSkippedStageCount() ) );
    SW_EXPECT_FALSE( closedEarly.isActive() );

    AutomationScenarioChain allPassed;
    allPassed.begin( { "a" }, ScenarioFailurePolicy::StopAtFailure, 2 );
    SW_EXPECT_FALSE( allPassed.onWindowClosed( AutomationRunResult::passed(), "a" ) );
    SW_EXPECT_TRUE( allPassed.getFinalResult() == AutomationResult::Passed );
}

/**
 * @brief [AutomationRunResultTest] 이미 통과한 단계 빼기는 첫 단계를 남기고 나머지를 체인 순서로 빼며, 거른 목록을 다시 걸러도 같다
 * @details 변이: 첫 단계를 빼면 첫 단언이 진다(첫 게임은 명령줄로 그 단계에 맞춰 선다). 다시 거를 때 목록이 줄면 마지막 단언이 진다(백엔드별 자식이 또 거른다).
 */
SW_TEST_CASE( AutomationRunResultTest, PassedStagesAreRemovedExceptTheFirst )
{
    const vector<string> listPath{ "game/a.scenario.xml", "game/b.scenario.xml", "game/c.scenario.xml", "game/d.scenario.xml" };
    const vector<string> listPassed{ "game/a.scenario.xml", "game/c.scenario.xml", "game/x.scenario.xml" };
    vector<string>       listRemoved;
    const vector<string> listKept = AutomationScenarioChainTestAccess::removePassedStages( listPath, listPassed, listRemoved );
    SW_EXPECT_TRUE( listKept == ( vector<string>{ "game/a.scenario.xml", "game/b.scenario.xml", "game/d.scenario.xml" } ) );
    SW_EXPECT_TRUE( listRemoved == ( vector<string>{ "game/c.scenario.xml" } ) );
    vector<string> listRemovedAgain;
    SW_EXPECT_TRUE( AutomationScenarioChainTestAccess::removePassedStages( listKept, listPassed, listRemovedAgain ) == listKept );
    SW_EXPECT_TRUE( listRemovedAgain.empty() );
}

/** @brief [AutomationRunResultTest] 부모 요약은 (단계 · 종류 · 까닭)이 같은 실패를 백엔드로 접는다 — 모든 백엔드가 진 것(전제)과 하나만 진 것(백엔드)이 갈린다 */
SW_TEST_CASE( AutomationRunResultTest, ParentFoldsTheSameFailureAcrossBackends )
{
    const vector<AutomationStageFailure> listStageFailure{
        {"game.vfxsort", "dx11", "GoldenMismatch",        "differs"},
        {"game.vfxsort", "dx12", "GoldenMismatch",        "differs"},
        {   "game.ssgi",   "vk",      "Assertion", "frame 3: got 2"},
        {"game.vfxsort",   "vk", "GoldenMismatch",        "differs"},
        {"game.vfxsort",   "gl", "GoldenMismatch",        "differs"},
    };
    const vector<string> listLine = AutomationPerBackendTestAccess::foldFailures( listStageFailure );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listLine.size() ) );
    SW_EXPECT_EQUAL( string( "game.vfxsort: GoldenMismatch dx11,dx12,vk,gl - differs" ), listLine[0] );
    SW_EXPECT_EQUAL( string( "game.ssgi: Assertion vk - frame 3: got 2" ), listLine[1] );
}

/** @brief [AutomationRunResultTest] 부모의 끝 줄은 종료 코드가 결과 이름을 정하고 단계 수를 싣는다(`WINDOWS_OK=` 와 같은 꼴) */
SW_TEST_CASE( AutomationRunResultTest, ParentResultLineNamesTheExitCode )
{
    SW_EXPECT_EQUAL( string( "SCENARIO_RESULT=PASSED stages=3 failed=0 notRun=0" ), AutomationPerBackendTestAccess::makeResultLine( 0, 3, 0, 0 ) );
    SW_EXPECT_EQUAL( string( "SCENARIO_RESULT=FAILED stages=4 failed=1 notRun=2" ),
                     AutomationPerBackendTestAccess::makeResultLine( AutomationExitCodeUtil::getExitStatus( AutomationResult::Failed ), 4, 1, 2 ) );
    SW_EXPECT_TRUE( StringUtil::startsWith( AutomationPerBackendTestAccess::makeResultLine( AutomationExitCodeUtil::getExitStatus( AutomationResult::TimedOut ), 1, 1, 0 ), "SCENARIO_RESULT=TIMEOUT " ) );
    SW_EXPECT_TRUE( StringUtil::startsWith( AutomationPerBackendTestAccess::makeResultLine( AutomationExitCodeUtil::getExitStatus( AutomationResult::LoadError ), 1, 1, 0 ), "SCENARIO_RESULT=LOAD_ERROR " ) );
    SW_EXPECT_TRUE( StringUtil::startsWith( AutomationPerBackendTestAccess::makeResultLine( AutomationExitCodeUtil::getExitStatus( AutomationResult::Skipped ), 1, 0, 0 ), "SCENARIO_RESULT=SKIPPED " ) );
}

SW_TEST_FILE_END()
