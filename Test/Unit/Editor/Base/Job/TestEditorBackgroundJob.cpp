// EditorBackgroundJobTest: 백그라운드 잡의 규약: 상태(없음 · 도는 중 · 끝남), 결과는 한 번만, 새 요청 뒤의 옛 세대는 입력도 결과도 쓰지 못한다, `start` 는 본문의 값만 싣는다(nogpu).
#include "pch.h"

#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/Job/EditorExternalToolJob.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorBackgroundJob )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 규약의 보호 멤버를 여는 잡입니다 — 제출하지 않고 워커의 차례를 테스트가 부른다. */
    class ProtocolJob final : public EditorBackgroundJob<int32, int32>
    {
    public:
        uint32             begin( int32 input ) { return beginRequest( input ); }
        [[nodiscard]] bool read( uint32 generation, int32& outInput ) const { return tryGetInput( _pState, generation, outInput ); }
        void               finish( uint32 generation, int32 result ) { publish( _pState, generation, std::move( result ) ); }
    };

    /** @brief `start` 에 넘기는 본문들입니다. */
    struct StartJobs
    {
        static optional<int32> doubleInput( const int32& input, const StopToken& /*stopToken*/ ) { return input * 2; }
        static optional<int32> publishNothing( const int32& /*input*/, const StopToken& /*stopToken*/ ) { return nullopt; }
    };
} // namespace

/** @brief [EditorBackgroundJobTest] 요청 전은 없음, 요청하면 도는 중, 결과는 한 번만 나오고 다시 없음이다 */
SW_TEST_CASE( EditorBackgroundJobTest, ResultIsTakenOnce )
{
    ProtocolJob task;
    int32       result = -1;
    SW_EXPECT_TRUE( task.take( result ) == AsyncLoadState::Idle );
    SW_EXPECT_FALSE( task.isPending() );

    const uint32 generation = task.begin( 7 );
    SW_EXPECT_TRUE( task.isPending() );
    SW_EXPECT_TRUE( task.take( result ) == AsyncLoadState::Pending );
    SW_EXPECT_EQUAL( -1, result ); // 끝나기 전에는 그대로다
    int32 input = 0;
    SW_REQUIRE_TRUE( task.read( generation, input ) );
    SW_EXPECT_EQUAL( 7, input );

    task.finish( generation, 70 );
    SW_EXPECT_FALSE( task.isPending() );
    SW_EXPECT_TRUE( task.take( result ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 70, result );
    SW_EXPECT_TRUE( task.take( result ) == AsyncLoadState::Idle );
}

/** @brief [EditorBackgroundJobTest] 새 요청 뒤의 옛 세대는 입력을 읽지도 결과를 싣지도 못하고, 새 요청은 가져가지 않은 옛 결과를 버린다 */
SW_TEST_CASE( EditorBackgroundJobTest, StaleGenerationIsIgnored )
{
    ProtocolJob  task;
    const uint32 stale   = task.begin( 1 );
    const uint32 current = task.begin( 2 );
    int32        value   = 0;
    SW_EXPECT_FALSE( task.read( stale, value ) );
    task.finish( stale, 10 );
    SW_EXPECT_TRUE( task.take( value ) == AsyncLoadState::Pending );
    task.finish( current, 20 );

    const uint32 next = task.begin( 3 ); // 20 은 가져가지 않았다
    SW_EXPECT_TRUE( task.take( value ) == AsyncLoadState::Pending );
    task.finish( next, 30 );
    SW_EXPECT_TRUE( task.take( value ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 30, value );
}

/**
 * @brief [EditorBackgroundJobTest] 버린 요청은 끝난 결과도, 아직 도는 워커가 나중에 싣는 결과도 다음 `take` 에 나오지 않는다
 * @details 취소한 반사 프로브 베이크의 접기 결과가 다음 베이크의 첫 `take` 에 나와 옛 경로에 쓰고 다른 프로브에 넘겨지던 자리다.
 */
SW_TEST_CASE( EditorBackgroundJobTest, DiscardedRequestNeverYieldsAResult )
{
    ProtocolJob  task;
    const uint32 finished = task.begin( 1 );
    task.finish( finished, 10 );
    task.discard(); // 끝났지만 가져가지 않은 결과
    int32 value = 0;
    SW_EXPECT_TRUE( task.take( value ) == AsyncLoadState::Idle );
    SW_EXPECT_FALSE( task.isPending() );

    const uint32 running = task.begin( 2 );
    task.discard(); // 아직 도는 워커
    SW_EXPECT_FALSE( task.read( running, value ) );
    task.finish( running, 20 );
    SW_EXPECT_TRUE( task.take( value ) == AsyncLoadState::Idle );
    SW_EXPECT_EQUAL( 0, value );
}

/**
 * @brief [EditorBackgroundJobTest] `start` 는 본문이 돌려준 값을 싣고, 본문이 값을 돌려주지 않으면 싣지 않아 잡이 `Running` 으로 남는다
 * @details 작업 시스템이 없으면 제출 자리에서 돌고 있으면 `waitAndTake` 가 기다리므로 두 실행 모두 같은 결과다.
 */
SW_TEST_CASE( EditorBackgroundJobTest, StartPublishesJobResult )
{
    EditorBackgroundJob<int32, int32> job;
    job.start<&StartJobs::doubleInput>( "TestEditorBackgroundJob.Double", 21 );
    int32 result = 0;
    SW_EXPECT_TRUE( job.waitAndTake( result ) == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 42, result );

    job.start<&StartJobs::publishNothing>( "TestEditorBackgroundJob.Nothing", 5 );
    result = -1;
    SW_EXPECT_TRUE( job.waitAndTake( result ) == AsyncLoadState::Pending );
    SW_EXPECT_EQUAL( -1, result );
}

/** @brief [EditorExternalToolJobTest] 스크립트 명령은 검색 경로의 실행기에 `-m Scripts <명령>` 을 주고, 요청하지 않은 잡은 줄도 결과도 없다 */
SW_TEST_CASE( EditorExternalToolJobTest, ScriptCommandAndIdleJob )
{
    const Process::Command command = EditorExternalToolJob::makeScriptsCommand( "package" );
    SW_EXPECT_TRUE( command._bSearchPath != 0 );
    SW_REQUIRE_TRUE( command._listArgument.size() >= 3 );
    const size_t argumentCount = command._listArgument.size();
    SW_EXPECT_EQUAL( string( "-m" ), command._listArgument[argumentCount - 3] );
    SW_EXPECT_EQUAL( string( "Scripts" ), command._listArgument[argumentCount - 2] );
    SW_EXPECT_EQUAL( string( "package" ), command._listArgument.back() );

    EditorExternalToolJob    job;
    EditorExternalToolResult result;
    vector<string>           listLine;
    job.takeLines( listLine );
    SW_EXPECT_TRUE( listLine.empty() );
    SW_EXPECT_TRUE( job.take( result ) == AsyncLoadState::Idle );
    job.cancelAndWait(); // 도는 것이 없어도 부를 수 있다
    SW_EXPECT_FALSE( job.isPending() );
}

SW_TEST_FILE_END()
