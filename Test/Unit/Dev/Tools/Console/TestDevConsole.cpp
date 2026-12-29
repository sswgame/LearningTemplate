// DevConsoleTest — 개발 콘솔의 줄 상태: 명령 실패는 실패 줄이다, 내장 명령 clear 가 출력 줄만 비우고 기록은 남긴다, 자동완성 후보에 내장 명령이 든다, 비밀 인자는 기록 · 출력에 남지 않는다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Console/DevConsole.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/GlobalVariable/GlobalVariableManagerTestAccess.h"
#include "Unit/Dev/Tools/Console/DevConsoleTestAccess.h"

SW_TEST_FILE_BEGIN( TestDevConsole )

using namespace sw;

namespace
{
    /** @brief 테스트 동안만 엔진 레지스트리에 올린 명령입니다(사라지면 구독이 뺀다). */
    class ScopedCommand
    {
    public:
        /** @param secretArgumentMask 가릴 인자 자리 비트(콘솔 가림은 등록이 밝힌 자리만 본다). */
        ScopedCommand( const utf8* pName, const utf8* pUsage, DevCommandFunction pFunc, uint32 secretArgumentMask = 0 )
            : _command{ pName, pUsage, "help", pFunc, nullptr, nullptr, nullptr, secretArgumentMask }
            , _registration{ engine::EngineScopeUtil::getSubsystem<DevCommandRegistrySubsystem>().subscribeEntry( &_command ) }
        {
        }
        ScopedCommand( const ScopedCommand& )            = delete;
        ScopedCommand& operator=( const ScopedCommand& ) = delete;

        bool isRegistered() const { return _registration.isActive(); }

    private:
        DevCommandRegistration _command;
        Subscription           _registration; ///< 줄 다음에 두어 줄보다 먼저 풀린다
    };

    /** @brief 받은 비밀번호를 견준 답입니다. 실행은 가리지 않은 줄로 돈다. */
    DevCommandResult runSecretLogin( const vector<string>& listArgument )
    {
        return DevCommandReply::ok( listArgument.size() == 2 && listArgument[1] == "hunter2" ? "accepted" : "wrong" );
    }

    /** @brief `ok` 면 성공, `fail` 이면 까닭을 담은 실패입니다. 인자 개수는 보지 않는다 — 사용법 글과 다르면 입구가 본문 전에 거절한다. */
    DevCommandResult runResultCommand( const vector<string>& listArgument )
    {
        if ( listArgument[0] == "fail" )
            return DevCommandFailure::make( "boom" );
        return DevCommandReply::ok( "done" );
    }
} // namespace

/**
 * @brief [DevConsoleTest] 명령 실패는 콘솔에서도 실패다. 까닭과 사용법을 오류 줄로 남기고, 성공 답은 오류 표시 없이 남는다
 */
SW_TEST_CASE( DevConsoleTest, CommandFailureIsAFailedLine )
{
    // 틀리면: 콘솔이 결과 형식 대신 답 글로 성공을 가르면 실패 단언이, 성공 답을 오류로 칠하면 성공 단언이 진다.
    SW_EXPECT_LOG( "DevCommand.Failed" );
    const ScopedCommand command( "test.result", "test.result <ok|fail>", &runResultCommand );
    SW_REQUIRE_TRUE( command.isRegistered() );
    DevConsole console( nullptr );

    SW_EXPECT_TRUE( console.submit( "test.result ok" ) == DevConsoleResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 2 }, console.getOutput().size() );
    SW_EXPECT_EQUAL( string( "done" ), console.getOutput()[1]._text );
    SW_EXPECT_TRUE( console.getOutput()[1]._bError == SW_FALSE );

    DevConsoleTestAccess::clearOutput( console );
    SW_EXPECT_TRUE( console.submit( "test.result fail" ) == DevConsoleResult::Failed );
    SW_REQUIRE_EQUAL( size_t{ 3 }, console.getOutput().size() );
    SW_EXPECT_EQUAL( string( "boom" ), console.getOutput()[1]._text );
    SW_EXPECT_EQUAL( string( "usage: test.result <ok|fail>" ), console.getOutput()[2]._text );
    SW_EXPECT_TRUE( console.getOutput()[1]._bError == SW_TRUE );

    const DevConsole::Reply refused = console.execute( "test.result" );
    SW_REQUIRE_TRUE( refused.has_value() == false );
    SW_EXPECT_TRUE( refused.error()._result == DevConsoleResult::Failed );
    SW_EXPECT_EQUAL( string( "usage: test.result <ok|fail>" ), refused.error()._reason );
}

/**
 * @brief [DevConsoleTest] 비밀번호를 받는 명령은 원래 줄로 돌되, 기록(위 화살표)과 출력 줄에는 비밀번호가 남지 않는다
 */
SW_TEST_CASE( DevConsoleTest, SecretArgumentStaysOutOfHistoryAndOutput )
{
    // 틀리면: 친 줄을 그대로 남기면 출력 · 기록 단언이, 가린 줄로 실행하면 답 단언이 진다.
    const ScopedCommand command( "test.secretlogin", "test.secretlogin <account> <password>", &runSecretLogin, 1u << 2 );
    SW_REQUIRE_TRUE( command.isRegistered() );
    DevConsole console( nullptr );
    SW_EXPECT_TRUE( console.submit( "test.secretlogin alice hunter2" ) == DevConsoleResult::Ok );
    SW_REQUIRE_EQUAL( size_t{ 1 }, DevConsoleTestAccess::getHistory( console ).size() );
    SW_EXPECT_EQUAL( string( "test.secretlogin alice ***" ), DevConsoleTestAccess::getHistory( console )[0] );
    SW_REQUIRE_EQUAL( size_t{ 2 }, console.getOutput().size() );
    SW_EXPECT_EQUAL( string( "> test.secretlogin alice ***" ), console.getOutput()[0]._text );
    SW_EXPECT_EQUAL( string( "accepted" ), console.getOutput()[1]._text );
}

/**
 * @brief [DevConsoleTest] 비밀 값 변수에 쓴 줄과 그 값을 읽은 답에는 값이 남지 않고, 값은 변수에 들어간다. 보통 글 변수의 줄은 그대로다
 */
SW_TEST_CASE( DevConsoleTest, SecretVariableStaysOutOfHistoryAndOutput )
{
    // 틀리면: 변수 줄을 가리지 않거나 글로 바꾸는 길이 값을 내면 "hunter2" 를 찾는 단언이, 가린 줄로 쓰면 값 단언이 진다.
    GlobalVariableManager variables;
    GlobalSecret          token;
    GlobalString          label;
    SW_REQUIRE_TRUE( GlobalVariableManagerTestAccess::registerVariable( variables, "gv_testToken", token, string{}, "test" ) );
    SW_REQUIRE_TRUE( GlobalVariableManagerTestAccess::registerVariable( variables, "gv_testLabel", label, string{}, "test" ) );
    DevConsole console( &variables );
    SW_EXPECT_TRUE( console.submit( "gv_testToken hunter2" ) == DevConsoleResult::Ok );
    SW_EXPECT_EQUAL( string_view( "hunter2" ), token.reveal().view() );
    SW_EXPECT_TRUE( console.submit( "set gv_testToken \"hunter2 more\"" ) == DevConsoleResult::Ok );
    SW_EXPECT_EQUAL( string_view( "hunter2 more" ), token.reveal().view() );
    SW_EXPECT_TRUE( console.submit( "get gv_testToken" ) == DevConsoleResult::Ok );
    SW_EXPECT_TRUE( console.submit( "gv_testLabel visible" ) == DevConsoleResult::Ok );

    const string arrHistory[] = { string( "gv_testToken ***" ), string( "set gv_testToken ***" ), string( "get gv_testToken" ), string( "gv_testLabel visible" ) };
    SW_REQUIRE_EQUAL( size_t{ SW_COUNT_OF( arrHistory ) }, DevConsoleTestAccess::getHistory( console ).size() );
    for ( size_t lineIndex = 0; lineIndex < SW_COUNT_OF( arrHistory ); ++lineIndex )
    {
        SW_EXPECT_EQUAL( arrHistory[lineIndex], DevConsoleTestAccess::getHistory( console )[lineIndex] );
    }
    for ( const DevConsoleLine& line : console.getOutput() )
    {
        SW_EXPECT_TRUE( line._text.find( "hunter2" ) == string::npos );
    }
}

/**
 * @brief [DevConsoleTest] `clear` 는 출력 줄을 모두 비우고 친 줄 · 답을 다시 남기지 않는다 — 기록(위 화살표)에는 남는다
 */
SW_TEST_CASE( DevConsoleTest, ClearEmptiesTheOutputAndKeepsTheHistory )
{
    DevConsole console( nullptr );
    console.appendNote( "one\ntwo" );
    SW_REQUIRE_EQUAL( size_t{ 2 }, console.getOutput().size() );

    SW_EXPECT_TRUE( console.submit( "  clear " ) == DevConsoleResult::Ok );
    SW_EXPECT_TRUE( console.getOutput().empty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, DevConsoleTestAccess::getHistory( console ).size() );
    SW_EXPECT_EQUAL( string( "clear" ), DevConsoleTestAccess::getHistory( console )[0] );

    console.appendNote( "three" );
    DevConsoleTestAccess::clearOutput( console );
    SW_EXPECT_TRUE( console.getOutput().empty() );
}

/**
 * @brief [DevConsoleTest] 줄을 들지 않는 길로 온 `clear` 는 답 없이 성공이고, 첫 낱말 자동완성 후보에 든다
 */
SW_TEST_CASE( DevConsoleTest, ClearIsABuiltinCommand )
{
    const DevConsole      console( nullptr );
    const DevConsole::Reply reply = console.execute( "clear" );
    SW_EXPECT_TRUE( reply.has_value() && reply->empty() );

    vector<string> listCandidate;
    DevConsoleTestAccess::collectCompletions( console, "cle", listCandidate );
    SW_EXPECT_TRUE( VectorUtil::contains( listCandidate, string( "clear" ) ) );
}

/**
 * @brief [DevConsoleTest] 답 글 이어 붙이기(`append` · `appendFormat`)는 순서대로 쌓이고, `okOrFailure` 는 성공이면 그 글이 답, 아니면 같은 글이 실패 까닭이다
 */
SW_TEST_CASE( DevConsoleTest, ReplyAppendsTextAndOkOrFailureSplitsOnTheFlag )
{
    // 틀리면: 이어 붙이기가 앞 글을 덮거나 서식 인자를 빠뜨리면 글 단언이, 실패에서 까닭을 잃거나 성공을 실패로 돌리면 결과 단언이 진다.
    DevCommandReply reply = DevCommandReply::ok();
    SW_EXPECT_TRUE( reply.toString().empty() );
    reply.append( "a" ).appendFormat( " %# of %#", 2, 3 ).append( "!" );
    SW_EXPECT_EQUAL( string( "a 2 of 3!" ), string( reply.toString() ) );

    const DevCommandResult succeeded = DevCommandReply::okOrFailure( true, reply.toString() );
    SW_REQUIRE_TRUE( succeeded.has_value() );
    SW_EXPECT_EQUAL( string( "a 2 of 3!" ), string( succeeded->toString() ) );

    const DevCommandResult failed = DevCommandReply::okOrFailure( false, reply.toString() );
    SW_REQUIRE_TRUE( failed.has_value() == false );
    SW_EXPECT_EQUAL( string( "a 2 of 3!" ), failed.error()._reason );

    const DevCommandResult failedFormat = DevCommandReply::okOrFailureFormat( false, "%# failed", 7 );
    SW_REQUIRE_TRUE( failedFormat.has_value() == false );
    SW_EXPECT_EQUAL( string( "7 failed" ), failedFormat.error()._reason );
}

SW_TEST_FILE_END()
