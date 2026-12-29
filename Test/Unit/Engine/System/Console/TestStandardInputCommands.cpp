// StandardInputCommands — 표준 입력 줄의 처리 상한(한 번에 처리하는 줄 · 쌓아 두는 줄 · 줄 길이)과 종료 뒤의 줄을 본다(nogpu). 읽기 스레드 없이 `dispatchLines` 를 부른다.
#include "pch.h"

#include "Engine/System/Console/StandardInputCommands.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestStandardInputCommands )

using namespace sw;

namespace
{
    /** @struct StandardInputCommandsTestAccess @brief `StandardInputCommands` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StandardInputCommandsTestAccess
    {
        static constexpr const utf8* kDispatchLines = "dispatchLines";

        static bool dispatchLines( vector<string>& inoutListLine, const StandardInputCommandDelegate& onCommand ) { return test::ReflectedMethod<bool( vector<string>&, const StandardInputCommandDelegate& )>::callStatic<StandardInputCommands>( kDispatchLines, inoutListLine, onCommand ); }
    };
} // namespace

/**
 * @brief [StandardInputCommandsTest] 한 번에 `kMaxLinesPerPoll` 줄만 실행하고 남은 줄은 다음 번이 잇는다 — 쌓인 명령이 한 프레임을 묶지 않는다
 * @details 변이: 상한 없이 모두 실행하면 첫 호출 뒤의 개수 단언이 진다.
 */
SW_TEST_CASE( StandardInputCommandsTest, DispatchRunsAtMostOneBatchPerCall )
{
    vector<string> listLine( StandardInputCommands::kMaxLinesPerPoll + 3, string( "status" ) );
    size_t         runCount  = 0;
    const StandardInputCommandDelegate onCommand = SW_DELEGATE_LAMBDA( StandardInputCommandDelegate, [&runCount]( string_view ) { ++runCount; } );

    SW_EXPECT_FALSE( StandardInputCommandsTestAccess::dispatchLines( listLine, onCommand ) );
    SW_EXPECT_EQUAL( StandardInputCommands::kMaxLinesPerPoll, runCount );
    SW_EXPECT_EQUAL( size_t( 3 ), listLine.size() );
    SW_EXPECT_FALSE( StandardInputCommandsTestAccess::dispatchLines( listLine, onCommand ) );
    SW_EXPECT_EQUAL( StandardInputCommands::kMaxLinesPerPoll + 3, runCount );
    SW_EXPECT_TRUE( listLine.empty() );
}

/**
 * @brief [StandardInputCommandsTest] 너무 긴 줄 · 넘친 줄 · 종료 뒤의 줄은 실행하지 않고 경고로 수를 남긴다
 * @details 변이: 줄 길이 · 쌓인 줄 수를 보지 않으면 첫 두 묶음이, 종료 뒤 줄을 말없이 버리면 마지막 묶음의 기대 로그가 진다.
 */
SW_TEST_CASE( StandardInputCommandsTest, OversizedAndTrailingLinesAreReported )
{
    size_t     runCount  = 0;
    const StandardInputCommandDelegate onCommand = SW_DELEGATE_LAMBDA( StandardInputCommandDelegate, [&runCount]( string_view ) { ++runCount; } );

    vector<string> listLong{ string( StandardInputCommands::kMaxLineBytes + 1, 'x' ) };
    SW_EXPECT_LOG( "StandardInput.LineTooLong" );
    SW_EXPECT_FALSE( StandardInputCommandsTestAccess::dispatchLines( listLong, onCommand ) );
    SW_EXPECT_EQUAL( size_t( 0 ), runCount );
    SW_EXPECT_TRUE( listLong.empty() );

    vector<string> listFlood( StandardInputCommands::kMaxPendingLines + 5, string( "status" ) );
    SW_EXPECT_LOG( "StandardInput.LinesDropped" );
    SW_EXPECT_FALSE( StandardInputCommandsTestAccess::dispatchLines( listFlood, onCommand ) );
    SW_EXPECT_EQUAL( StandardInputCommands::kMaxPendingLines - StandardInputCommands::kMaxLinesPerPoll, listFlood.size() );

    runCount                 = 0;
    vector<string> listQuit = { string( "status" ), string( " quit " ), string( "status" ), string( "status" ) };
    SW_EXPECT_LOG( "App.QuitRequested" );
    SW_EXPECT_LOG( "StandardInput.LinesAfterQuit" );
    SW_EXPECT_TRUE( StandardInputCommandsTestAccess::dispatchLines( listQuit, onCommand ) );
    SW_EXPECT_EQUAL( size_t( 1 ), runCount );
    SW_EXPECT_TRUE( listQuit.empty() );
}

/**
 * @brief [StandardInputCommandsTest] 쌓인 줄이 넘쳐도 넘친 뒤쪽의 종료 명령은 버리지 않는다 — 앞 줄을 다 돈 뒤 종료한다
 * @details 변이: 넘친 줄을 통째로 버리면 종료 요청이 사라져 마지막 호출이 false 다.
 */
SW_TEST_CASE( StandardInputCommandsTest, QuitBeyondPendingLimitIsKept )
{
    vector<string> listLine( StandardInputCommands::kMaxPendingLines + 5, string( "status" ) );
    listLine.back()                              = string( "stop" );
    const StandardInputCommandDelegate onCommand = SW_DELEGATE_LAMBDA( StandardInputCommandDelegate, []( string_view ) {} );

    SW_EXPECT_LOG( "StandardInput.LinesDropped" );
    SW_EXPECT_LOG( "App.QuitRequested" );
    bool bQuit = false;
    while ( listLine.empty() == false && bQuit == false )
    {
        bQuit = StandardInputCommandsTestAccess::dispatchLines( listLine, onCommand );
    }
    SW_EXPECT_TRUE( bQuit );
    SW_EXPECT_TRUE( listLine.empty() );
}

SW_TEST_FILE_END()
