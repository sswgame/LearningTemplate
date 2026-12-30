// ProfilerTraceFile — Trace Event JSON 의 형식 · 이름 · 마이크로초 단위 · 머리말, 되읽기, 여러 프로세스 합치기, 표식 · 네트워크 흐름. TraceRecorder — 종료 · 느린 틱 · 긴 캡처, 명령이 쥔 요청의 되돌리기.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Profiling/ProfilerLaunchSubsystem.h"
#include "Dev/Tools/Profiling/ProfilerTraceFile.h"
#include "Dev/Tools/Profiling/TraceRecorder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Console/Interface/DevCommandRegistrySubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if !defined( SW_SHIPPING )

SW_TEST_FILE_BEGIN( TestProfilerTraceFile )
using namespace sw;

namespace
{
    /** @struct ProfilerTraceFileTestAccess @brief `ProfilerTraceFile` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProfilerTraceFileTestAccess
    {
        static constexpr const utf8* kParseTraceJSON = "parseTraceJSON";

        static expected<ProfilerLoadedTrace> parseTraceJSON( string_view json ) { return test::ReflectedMethod<expected<ProfilerLoadedTrace>( string_view )>::callStatic<ProfilerTraceFile>( kParseTraceJSON, json ); }
    };

    /** @struct TraceRecorderTestAccess @brief `TraceRecorder` 의 비공개 값을 테스트에 엽니다. */
    struct TraceRecorderTestAccess
    {
        static constexpr const utf8* kSlowFramesUntilSaveField = "_slowFramesUntilSave";

        static uint32 getSlowFramesUntilSave( const TraceRecorder& self ) { return test::ReflectedFieldRead::read<uint32>( self, kSlowFramesUntilSaveField ); }
    };

    sw::vector<sw::ProfilerTimelineThread> makeThreads()
    {
        sw::vector<sw::ProfilerTimelineThread> listThread;
        sw::ProfilerTimelineThread             main;
        main._name = "Main \"GT\"";
        main._listEvent.push_back( { 1000, 5500, 0, 0 } );
        main._listEvent.push_back( { 2000, 2500, 1, 1 } );
        listThread.push_back( main );
        sw::ProfilerTimelineThread worker;
        worker._name = "Worker 1";
        worker._listEvent.push_back( { 3000, 3001, 9, 0 } ); // 이름 표 밖의 슬롯
        listThread.push_back( worker );
        return listThread;
    }

    sw::ProfilerTraceMeta makeMeta()
    {
        sw::ProfilerTraceMeta meta;
        meta._processName          = "Game";
        meta._processID            = 4242;
        meta._wallUnixMilliseconds = 1700000000123;
        meta._monotonicNanoseconds = 987654321;
        return meta;
    }

    /** @brief 합치기 테스트용 — 이름 · 호스트 · pid · 시계 쌍만 다른 트레이스 하나. */
    sw::string makeProcessTrace( const sw::string& processName, const sw::string& hostName, int32 processID, int64 wallMilliseconds,
                                 uint64 monotonicNanoseconds )
    {
        sw::ProfilerTraceMeta meta = makeMeta();
        meta._processName          = processName;
        meta._hostName             = hostName;
        meta._processID            = processID;
        meta._wallUnixMilliseconds = wallMilliseconds;
        meta._monotonicNanoseconds = monotonicNanoseconds;
        return sw::ProfilerTraceFile::makeTraceJSON( makeThreads(), { 1000 }, { "GT.Frame", "GT.Scene.tick" }, meta );
    }

    /** @brief 합친 문서에서 @p pid 의 "GT.Frame" 완전 이벤트 시각(마이크로초)입니다. 없으면 -1. */
    float64 findFrameTimestamp( const sw::JSONValue& events, int64 pid )
    {
        for ( size_t index = 0; index < events.size(); ++index )
        {
            const sw::JSONValue event                 = events.at( index );
            const bool          bGameThreadFrameEvent = event.get( "ph" ).asString() == "X" && event.get( "name" ).asString() == "GT.Frame" && event.get( "pid" ).read<int64>().value() == pid;
            if ( bGameThreadFrameEvent )
                return event.get( "ts" ).read<float64>().value();
        }
        return -1.0;
    }
} // namespace

/**
 * @brief [ProfilerTraceExportTest] 사건은 완전 이벤트 · 스레드 이름은 메타 이벤트 · 프레임은 인스턴트로 나가고 시각은 마이크로초다
 */
SW_TEST_CASE( ProfilerTraceExportTest, EmitsCompleteEventsMetaAndFrameMarks )
{
    const sw::vector<sw::string> listName{ "GT.Frame", "GT.Scene.tick" };
    const sw::string             json = sw::ProfilerTraceFile::makeTraceJSON( makeThreads(), { 1000, 6000 }, listName, makeMeta() );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    const sw::JSONValue root = document.getRoot();
    SW_EXPECT_EQUAL( sw::string( "Game" ), root.get( "otherData" ).get( "processName" ).asString() );
    SW_EXPECT_EQUAL( static_cast<int64>( 4242 ), root.get( "otherData" ).get( "processID" ).read<int64>().value() );
    SW_EXPECT_EQUAL( static_cast<int64>( 1700000000123 ), root.get( "otherData" ).get( "wallUnixMilliseconds" ).read<int64>().value() );
    SW_EXPECT_EQUAL( static_cast<int64>( 987654321 ), root.get( "otherData" ).get( "monotonicNanoseconds" ).read<int64>().value() );

    const sw::JSONValue events = root.get( "traceEvents" );
    SW_REQUIRE_TRUE( events.isArray() );
    size_t completeCount = 0;
    size_t metaCount     = 0;
    size_t instantCount  = 0;
    bool   bFoundFirst   = false;
    bool   bFoundUnnamed = false;
    bool   bFoundThread  = false;
    for ( size_t index = 0; index < events.size(); ++index )
    {
        const sw::JSONValue event = events.at( index );
        const sw::string    phase = event.get( "ph" ).asString();
        if ( phase == "X" )
        {
            ++completeCount;
            SW_EXPECT_EQUAL( static_cast<int64>( 4242 ), event.get( "pid" ).read<int64>().value() );
            if ( event.get( "name" ).asString() == "GT.Frame" )
            {
                bFoundFirst = true;
                SW_EXPECT_EQUAL( 1.0, event.get( "ts" ).read<float64>().value() );  // 1000 ns = 1 us
                SW_EXPECT_EQUAL( 4.5, event.get( "dur" ).read<float64>().value() ); // 4500 ns = 4.5 us
                SW_EXPECT_EQUAL( static_cast<int64>( 1 ), event.get( "tid" ).read<int64>().value() );
            }
            if ( event.get( "name" ).asString() == "slot 9" )
                bFoundUnnamed = true;
        }
        else if ( phase == "M" )
        {
            ++metaCount;
            if ( event.get( "name" ).asString() == "thread_name" && event.get( "args" ).get( "name" ).asString() == "Main \"GT\"" )
                bFoundThread = true;
        }
        else if ( phase == "i" )
        {
            ++instantCount;
        }
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), completeCount );
    SW_EXPECT_EQUAL( static_cast<size_t>( 3 ), metaCount ); // process_name + 스레드 둘
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), instantCount );
    SW_EXPECT_TRUE( bFoundFirst );
    SW_EXPECT_TRUE( bFoundUnnamed );
    SW_EXPECT_TRUE( bFoundThread );
}

/**
 * @brief [ProfilerTraceExportTest] `JSONWriter` 로 옮긴 뒤에도 출력 바이트가 손으로 이어 붙이던 때와 같다(이스케이프 · 마이크로초 세 자리 · 잘림 · 표식 · 흐름)
 * @details 기대 글은 옮기기 전 코드(`appendQuoted` + JSON 이스케이프, `appendMicroseconds`)가 내던 바이트다. 뷰어 · 합치기 · 외부 도구가 이 모양을 읽는다.
 */
SW_TEST_CASE( ProfilerTraceExportTest, OutputBytesMatchTheConcatenatedFormat )
{
    sw::ProfilerTraceMeta meta = makeMeta();
    meta._hostName             = "PC\t1";
    meta._bTruncated           = true;
    meta._listMarker.push_back( { "Slow \"tick\"", 2000 } );
    meta._listFlow.push_back( { 3000, 0x1ABCull, 0x81, sw::NetFlowDirection::Send } );
    meta._listFlow.push_back( { 4000, 0x1ABCull, 0x81, sw::NetFlowDirection::Receive } );
    const sw::string json = sw::ProfilerTraceFile::makeTraceJSON( makeThreads(), { 1000 }, { "GT.Frame", "GT.Scene.tick" }, meta );

    const sw::string expected =
        R"json({"displayTimeUnit":"ms","otherData":{"processName":"Game","hostName":"PC\t1","processID":4242,"wallUnixMilliseconds":1700000000123,)json"
        R"json("monotonicNanoseconds":987654321,"truncated":true},"traceEvents":[)json"
        R"json({"name":"process_name","ph":"M","pid":4242,"tid":0,"args":{"name":"Game"}},)json"
        R"json({"name":"thread_name","ph":"M","pid":4242,"tid":1,"args":{"name":"Main \"GT\""}},)json"
        R"json({"name":"GT.Frame","cat":"cpu","ph":"X","pid":4242,"tid":1,"ts":1.000,"dur":4.500},)json"
        R"json({"name":"GT.Scene.tick","cat":"cpu","ph":"X","pid":4242,"tid":1,"ts":2.000,"dur":0.500},)json"
        R"json({"name":"thread_name","ph":"M","pid":4242,"tid":2,"args":{"name":"Worker 1"}},)json"
        R"json({"name":"slot 9","cat":"cpu","ph":"X","pid":4242,"tid":2,"ts":3.000,"dur":0.001},)json"
        R"json({"name":"TRUNCATED (event budget reached)","cat":"trace","ph":"i","s":"g","pid":4242,"tid":0,"ts":5.500},)json"
        R"json({"name":"Slow \"tick\"","cat":"marker","ph":"i","s":"g","pid":4242,"tid":0,"ts":2.000},)json"
        R"json({"name":"Frame","cat":"frame","ph":"i","s":"g","pid":4242,"tid":0,"ts":1.000},)json"
        R"json({"name":"thread_name","ph":"M","pid":4242,"tid":3,"args":{"name":"Net messages"}},)json"
        R"json({"name":"send 0x81","cat":"net","ph":"X","pid":4242,"tid":3,"ts":3.000,"dur":1},)json"
        R"json({"name":"net","cat":"net","ph":"s","id":"0x1ABC","pid":4242,"tid":3,"ts":3.000},)json"
        R"json({"name":"recv 0x81","cat":"net","ph":"X","pid":4242,"tid":3,"ts":4.000,"dur":1},)json"
        R"json({"name":"net","cat":"net","ph":"f","bp":"e","id":"0x1ABC","pid":4242,"tid":3,"ts":4.000}]})json"
        "\n";
    SW_EXPECT_EQUAL( expected, json );
}

/**
 * @brief [ProfilerTraceExportTest] 사건이 없어도 파일은 유효한 JSON 이다
 */
SW_TEST_CASE( ProfilerTraceExportTest, EmptyInputIsStillValidJSON )
{
    const sw::string json = sw::ProfilerTraceFile::makeTraceJSON( {}, {}, {}, makeMeta() );
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), document.getRoot().get( "traceEvents" ).size() ); // process_name 하나
}

/**
 * @brief [ProfilerTraceExportTest] `profile.trace` 첫 낱말 — 하위 명령(save · record · merge)은 그 글자 그대로, 켬 · 끔은 불리언 철자 표 하나로 읽는다
 * @details 하위 명령 철자가 불리언 철자와 겹치지 않는다(겹치면 어느 쪽으로 읽을지 갈린다). 모르는 글은 Unknown 이다.
 */
SW_TEST_CASE( ProfilerTraceExportTest, CommandWordUsesOneBoolSpellingTable )
{
    using Word = sw::ProfilerLaunchSubsystem::CommandWord;
    bool bOn{ false };
    SW_EXPECT_TRUE( sw::ProfilerLaunchSubsystem::parseCommandWord( "save", bOn ) == Word::Save );
    SW_EXPECT_TRUE( sw::ProfilerLaunchSubsystem::parseCommandWord( "record", bOn ) == Word::Record );
    SW_EXPECT_TRUE( sw::ProfilerLaunchSubsystem::parseCommandWord( "merge", bOn ) == Word::Merge );
    for ( const utf8* pText : { "on", "ON", "1", "true", "yes" } )
    {
        bOn = false;
        SW_EXPECT_TRUE_MSG( sw::ProfilerLaunchSubsystem::parseCommandWord( pText, bOn ) == Word::Switch && bOn, pText );
    }
    for ( const utf8* pText : { "off", "Off", "0", "false", "no" } )
    {
        bOn = true;
        SW_EXPECT_TRUE_MSG( sw::ProfilerLaunchSubsystem::parseCommandWord( pText, bOn ) == Word::Switch && bOn == false, pText );
    }
    for ( const utf8* pText : { "", "2", "start", "Save" } )
    {
        SW_EXPECT_TRUE_MSG( sw::ProfilerLaunchSubsystem::parseCommandWord( pText, bOn ) == Word::Unknown, pText );
    }
}

/**
 * @brief [ProfilerTraceExportTest] 잘린 캡처는 머리말과 전역 표식으로 알린다
 */
SW_TEST_CASE( ProfilerTraceExportTest, TruncatedCaptureIsMarked )
{
    sw::ProfilerTraceMeta meta = makeMeta();
    meta._bTruncated           = true;
    const sw::string json      = sw::ProfilerTraceFile::makeTraceJSON( makeThreads(), {}, { "a", "b" }, meta );
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    const sw::JSONValue root = document.getRoot();
    SW_EXPECT_TRUE( root.get( "otherData" ).get( "truncated" ).read<bool>().value() );
    bool bFoundMark = false;
    for ( size_t index = 0; index < root.get( "traceEvents" ).size(); ++index )
    {
        if ( root.get( "traceEvents" ).at( index ).get( "name" ).asString().find( "TRUNCATED" ) != sw::string::npos )
            bFoundMark = true;
    }
    SW_EXPECT_TRUE( bFoundMark );
}

/**
 * @brief [ProfilerTraceExportTest] 낸 파일을 다시 읽으면 스레드 이름 · 구간 이름 · 시각 · 깊이 · 프레임 경계가 돌아온다
 */
SW_TEST_CASE( ProfilerTraceExportTest, WrittenFileParsesBackWithDepthAndNames )
{
    const sw::vector<sw::string> listName{ "GT.Frame", "GT.Scene.tick" };
    const sw::string             json = sw::ProfilerTraceFile::makeTraceJSON( makeThreads(), { 1000, 6000 }, listName, makeMeta() );

    const sw::expected<sw::ProfilerLoadedTrace> parsed = ProfilerTraceFileTestAccess::parseTraceJSON( json );
    SW_REQUIRE_TRUE( parsed.has_value() );
    const sw::ProfilerLoadedTrace& trace = *parsed;
    SW_EXPECT_EQUAL( sw::string( "Game" ), trace._meta._processName );
    SW_EXPECT_EQUAL( static_cast<int32>( 4242 ), trace._meta._processID );
    SW_EXPECT_EQUAL( static_cast<int64>( 1700000000123 ), trace._meta._wallUnixMilliseconds );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), trace._listThread.size() );
    SW_EXPECT_EQUAL( sw::string( "Main \"GT\"" ), trace._listThread[0]._name );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), trace._listThread[0]._listEvent.size() );
    const sw::ProfilerTimelineEvent& outer = trace._listThread[0]._listEvent[0];
    const sw::ProfilerTimelineEvent& inner = trace._listThread[0]._listEvent[1];
    SW_EXPECT_EQUAL( 1000ull, outer._beginNanos );
    SW_EXPECT_EQUAL( 5500ull, outer._endNanos );
    SW_EXPECT_EQUAL( static_cast<uint16>( 0 ), outer._depth );
    SW_EXPECT_EQUAL( static_cast<uint16>( 1 ), inner._depth ); // 겹침으로 다시 센다
    SW_EXPECT_EQUAL( sw::string( "GT.Frame" ), trace._listSlotName[outer._slot] );
    SW_EXPECT_EQUAL( sw::string( "GT.Scene.tick" ), trace._listSlotName[inner._slot] );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), trace._listFrameBegin.size() );
    SW_EXPECT_EQUAL( 6000ull, trace._listFrameBegin[1] );
    SW_EXPECT_EQUAL( 1000ull, trace._beginNanos );
    SW_EXPECT_EQUAL( 5500ull, trace._endNanos );
}

/**
 * @brief [ProfilerTraceExportTest] 깨진 글 · 사건 없는 글은 이유와 함께 거절한다
 */
SW_TEST_CASE( ProfilerTraceExportTest, ParseRejectsBrokenAndEmptyInput )
{
    SW_EXPECT_LOG( "JSON.ParseError" ); // "not json" 을 읽는 JSON 문서가 알린다 — 나머지 거절은 오류 글로만 돌아온다
    const sw::expected<sw::ProfilerLoadedTrace> notJSON = ProfilerTraceFileTestAccess::parseTraceJSON( "not json" );
    SW_REQUIRE_FALSE( notJSON.has_value() );
    SW_EXPECT_FALSE( notJSON.error().message().empty() );
    SW_EXPECT_FALSE( ProfilerTraceFileTestAccess::parseTraceJSON( "{\"traceEvents\":[]}" ).has_value() );
    SW_EXPECT_FALSE( ProfilerTraceFileTestAccess::parseTraceJSON( "{\"other\":1}" ).has_value() );
    // 배열만 있는 형식과 다른 도구가 낸 최소 파일도 읽는다.
    const sw::expected<sw::ProfilerLoadedTrace> trace = ProfilerTraceFileTestAccess::parseTraceJSON( "[{\"name\":\"a\",\"ph\":\"X\",\"pid\":1,\"tid\":7,\"ts\":5,\"dur\":2}]" );
    SW_REQUIRE_TRUE( trace.has_value() );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), trace->_listThread.size() );
    SW_EXPECT_EQUAL( sw::string( "tid 7" ), trace->_listThread[0]._name );
    // 음수 · int64 나노초를 넘는 시각은 정수로 바꾸지 않고 거절한다(그대로 바꾸면 정의되지 않은 값이 들어갔다).
    SW_EXPECT_FALSE( ProfilerTraceFileTestAccess::parseTraceJSON( "[{\"name\":\"a\",\"ph\":\"X\",\"ts\":5,\"dur\":-2}]" ).has_value() );
    SW_EXPECT_FALSE( ProfilerTraceFileTestAccess::parseTraceJSON( "[{\"name\":\"a\",\"ph\":\"X\",\"ts\":1e30,\"dur\":2}]" ).has_value() );
    SW_EXPECT_FALSE( ProfilerTraceFileTestAccess::parseTraceJSON( "[{\"name\":\"a\",\"ph\":\"X\",\"ts\":5,\"dur\":2},{\"name\":\"Frame\",\"ph\":\"i\",\"ts\":-1}]" ).has_value() );
}

/**
 * @brief [ProfilerTraceExportTest] 같은 기계의 두 프로세스는 단조 시계를 나눠 쓰므로 옮기지 않고, 프로세스마다 줄 묶음이 하나다
 */
SW_TEST_CASE( ProfilerTraceExportTest, MergeKeepsSameHostTimestamps )
{
    const sw::vector<sw::ProfilerTraceFile::MergeInput> listInput{
        {makeProcessTrace( "Server", "PC1", 100, 1700000000000, 987654321 ),        ""},
        {makeProcessTrace( "Client", "PC1", 200, 1700000000999, 987654321 ), "Client1"},
    };
    const sw::expected<sw::ProfilerTraceFile::Merged> merged = sw::ProfilerTraceFile::mergeTraceJSON( listInput );
    SW_REQUIRE_TRUE( merged.has_value() );
    const sw::string& json = merged->_json;

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    const sw::JSONValue root   = document.getRoot();
    const sw::JSONValue events = root.get( "traceEvents" );
    SW_EXPECT_EQUAL( 1.0, findFrameTimestamp( events, 100 ) );
    SW_EXPECT_EQUAL( 1.0, findFrameTimestamp( events, 200 ) ); // 벽시계가 달라도 같은 기계면 그대로
    const sw::JSONValue sources = root.get( "otherData" ).get( "sources" );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), sources.size() );
    SW_EXPECT_EQUAL( sw::string( "Client1" ), sources.at( 1 ).get( "label" ).asString() );
    SW_EXPECT_EQUAL( sw::string( "same host (exact)" ), sources.at( 1 ).get( "alignment" ).asString() );

    size_t processNameCount = 0;
    for ( size_t index = 0; index < events.size(); ++index )
    {
        if ( events.at( index ).get( "name" ).asString() == "process_name" )
            ++processNameCount;
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), processNameCount );

    // 다시 읽으면 스레드 줄 이름 앞에 프로세스가 붙는다(두 프로세스의 같은 스레드 이름을 가른다).
    const sw::expected<sw::ProfilerLoadedTrace> parsed = ProfilerTraceFileTestAccess::parseTraceJSON( json );
    SW_REQUIRE_TRUE( parsed.has_value() );
    const sw::ProfilerLoadedTrace& trace = *parsed;
    SW_REQUIRE_EQUAL( static_cast<size_t>( 4 ), trace._listThread.size() );
    SW_EXPECT_TRUE( trace._listThread[0]._name.find( "Server" ) == 0 );
    SW_EXPECT_TRUE( trace._listThread[2]._name.find( "Client1" ) == 0 );
}

/**
 * @brief [ProfilerTraceExportTest] 다른 기계의 파일은 벽시계 − 단조 시계 차이만큼 옮기고, 겹치는 pid 는 새 번호를 받고, 흐름 이벤트는 그대로 간다
 */
SW_TEST_CASE( ProfilerTraceExportTest, MergeShiftsOtherHostsByWallClock )
{
    // 기준: 벽 T, 단조 M. 다른 기계: 벽 T + 1000 ms, 단조 M + 500 ms → 그 기계의 사건은 500 ms 뒤로 간다.
    sw::string clientJSON = makeProcessTrace( "Client", "PC2", 100, 1700000001000, 987654321 + 500000000ull );
    // 흐름 끝(`f`)을 하나 붙인다 — id 로 보낸 쪽과 이어진다.
    const size_t closing = clientJSON.rfind( "]}" );
    SW_REQUIRE_TRUE( closing != sw::string::npos );
    clientJSON.insert( closing, ",{\"name\":\"msg\",\"cat\":\"net\",\"ph\":\"f\",\"bp\":\"e\",\"id\":77,\"pid\":100,\"tid\":1,\"ts\":2}" );

    const sw::vector<sw::ProfilerTraceFile::MergeInput> listInput{
        { makeProcessTrace( "Server", "PC1", 100, 1700000000000, 987654321 ), "" },
        { clientJSON, "" },
    };
    const sw::expected<sw::ProfilerTraceFile::Merged> merged = sw::ProfilerTraceFile::mergeTraceJSON( listInput );
    SW_REQUIRE_TRUE( merged.has_value() );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( merged->_json ) );
    const sw::JSONValue events = document.getRoot().get( "traceEvents" );
    SW_EXPECT_EQUAL( 1.0, findFrameTimestamp( events, 100 ) );
    SW_EXPECT_EQUAL( 500001.0, findFrameTimestamp( events, 101 ) ); // pid 100 이 겹쳐 101

    bool bFoundFlow = false;
    for ( size_t index = 0; index < events.size(); ++index )
    {
        const sw::JSONValue event = events.at( index );
        if ( event.get( "ph" ).asString() == "f" )
        {
            bFoundFlow = true;
            SW_EXPECT_EQUAL( static_cast<int64>( 77 ), event.get( "id" ).read<int64>().value() );
            SW_EXPECT_EQUAL( static_cast<int64>( 101 ), event.get( "pid" ).read<int64>().value() );
            SW_EXPECT_EQUAL( 500002.0, event.get( "ts" ).read<float64>().value() );
        }
    }
    SW_EXPECT_TRUE( bFoundFlow );
    const sw::JSONValue sources = document.getRoot().get( "otherData" ).get( "sources" );
    SW_EXPECT_EQUAL( static_cast<int64>( 500000000 ), sources.at( 1 ).get( "shiftNanoseconds" ).read<int64>().value() );
}

/**
 * @brief [ProfilerTraceExportTest] 하나뿐이거나 깨진 입력은 이유와 함께 거절한다
 */
SW_TEST_CASE( ProfilerTraceExportTest, MergeRejectsBadInput )
{
    SW_EXPECT_LOG( "JSON.ParseError" ); // 깨진 입력을 읽는 JSON 문서가 알린다
    sw::vector<sw::ProfilerTraceFile::MergeInput> listInput;
    listInput.push_back( { makeProcessTrace( "A", "PC1", 1, 0, 0 ), "" } );
    const sw::expected<sw::ProfilerTraceFile::Merged> single = sw::ProfilerTraceFile::mergeTraceJSON( listInput );
    SW_REQUIRE_FALSE( single.has_value() );
    SW_EXPECT_FALSE( single.error().message().empty() );
    listInput.push_back( { "not json", "" } );
    const sw::expected<sw::ProfilerTraceFile::Merged> broken = sw::ProfilerTraceFile::mergeTraceJSON( listInput );
    SW_REQUIRE_FALSE( broken.has_value() );
    SW_EXPECT_TRUE( broken.error().detail().find( "input 1" ) == 0 ); // 어느 입력이 깨졌는지 까닭 앞에 붙는다

    // 시계 머리말 · 시각이 범위를 넘는 파일은 옮길 양을 셈하다 넘치지 않고 거절한다
    listInput[1] = { makeProcessTrace( "B", "PC2", 2, 9000000000000000000, 0 ), "" };
    SW_EXPECT_FALSE( sw::ProfilerTraceFile::mergeTraceJSON( listInput ).has_value() );
    listInput[1] = { makeProcessTrace( "B", "PC2", 2, 1700000000000, 1700000000000 * 1000000ull + 1 ), "" }; // 단조 시계가 벽시계보다 크다
    SW_EXPECT_FALSE( sw::ProfilerTraceFile::mergeTraceJSON( listInput ).has_value() );
    listInput[1] = { "[{\"name\":\"a\",\"ph\":\"X\",\"pid\":2,\"ts\":1e30,\"dur\":2}]", "" };
    SW_EXPECT_FALSE( sw::ProfilerTraceFile::mergeTraceJSON( listInput ).has_value() );
}

/**
 * @brief [ProfilerTraceExportTest] 표식(느린 틱)은 전역 인스턴트로 나가고 머리말에 호스트 이름이 있다
 */
SW_TEST_CASE( ProfilerTraceExportTest, MarkersAndHostNameAreWritten )
{
    sw::ProfilerTraceMeta meta = makeMeta();
    meta._hostName             = "PC1";
    meta._listMarker.push_back( { "Slow tick 45.2 ms", 2000 } );
    const sw::string json = sw::ProfilerTraceFile::makeTraceJSON( makeThreads(), {}, { "a", "b" }, meta );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    SW_EXPECT_EQUAL( sw::string( "PC1" ), document.getRoot().get( "otherData" ).get( "hostName" ).asString() );
    const sw::JSONValue events     = document.getRoot().get( "traceEvents" );
    bool                bFoundMark = false;
    for ( size_t index = 0; index < events.size(); ++index )
    {
        const sw::JSONValue event = events.at( index );
        if ( event.get( "name" ).asString() == "Slow tick 45.2 ms" )
        {
            bFoundMark = true;
            SW_EXPECT_EQUAL( sw::string( "i" ), event.get( "ph" ).asString() );
            SW_EXPECT_EQUAL( 2.0, event.get( "ts" ).read<float64>().value() );
        }
    }
    SW_EXPECT_TRUE( bFoundMark );

    const sw::expected<sw::ProfilerLoadedTrace> parsed = ProfilerTraceFileTestAccess::parseTraceJSON( json );
    SW_REQUIRE_TRUE( parsed.has_value() );
    const sw::ProfilerLoadedTrace& trace = *parsed;
    SW_EXPECT_EQUAL( sw::string( "PC1" ), trace._meta._hostName );
}

/**
 * @brief [ProfilerTraceExportTest] 네트워크 흐름은 "Net messages" 줄에 구간 하나와 흐름 이벤트(보냄 `s`, 받음 `f` + `bp:e`)로 나가고 id 는 16 진 글이다
 * @details 흐름 이벤트는 감싸는 구간에 묶여야 뷰어가 화살표를 그린다. 같은 시각의 1 us 구간이 그 자리다. 읽기(`parseTraceJSON`)는 구간만 읽는다.
 */
SW_TEST_CASE( ProfilerTraceExportTest, NetFlowsAreWrittenAsBoundFlowEvents )
{
    sw::ProfilerTraceMeta meta = makeMeta();
    meta._listFlow.push_back( { 3000, 0x1ABCull, 0x81, sw::NetFlowDirection::Send } );
    meta._listFlow.push_back( { 4000, 0x1ABCull, 0x81, sw::NetFlowDirection::Receive } );
    const sw::string json = sw::ProfilerTraceFile::makeTraceJSON( makeThreads(), {}, { "a", "b" }, meta );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( json ) );
    const sw::JSONValue events       = document.getRoot().get( "traceEvents" );
    int64               flowTid      = -1;
    uint32              sliceCount   = 0;
    bool                bFoundStart  = false;
    bool                bFoundFinish = false;
    for ( size_t index = 0; index < events.size(); ++index )
    {
        const sw::JSONValue event = events.at( index );
        const sw::string    phase = event.get( "ph" ).asString();
        if ( phase == "M" && event.get( "args" ).get( "name" ).asString() == "Net messages" )
            flowTid = event.get( "tid" ).read<int64>().value();
        if ( phase == "X" && event.get( "cat" ).asString() == "net" )
            ++sliceCount;
        if ( phase == "s" )
        {
            bFoundStart = true;
            SW_EXPECT_EQUAL( sw::string( "0x1ABC" ), event.get( "id" ).asString() );
            SW_EXPECT_EQUAL( 3.0, event.get( "ts" ).read<float64>().value() );
        }
        if ( phase == "f" )
        {
            bFoundFinish = true;
            SW_EXPECT_EQUAL( sw::string( "0x1ABC" ), event.get( "id" ).asString() );
            SW_EXPECT_EQUAL( sw::string( "e" ), event.get( "bp" ).asString() );
            SW_EXPECT_EQUAL( flowTid, event.get( "tid" ).read<int64>().value() );
        }
    }
    SW_EXPECT_TRUE( flowTid > 0 );
    SW_EXPECT_EQUAL( 2u, sliceCount );
    SW_EXPECT_TRUE( bFoundStart );
    SW_EXPECT_TRUE( bFoundFinish );

    SW_EXPECT_TRUE( ProfilerTraceFileTestAccess::parseTraceJSON( json ).has_value() );
}

/**
 * @brief [ProfilerTraceExportTest] 종료 저장은 프레임을 한 번도 돌지 않은 프로세스도 기동 사건을 저장한다
 * @details 멀티 프로세스 재생의 클라이언트가 접속 직후 멈추면 프레임 표시가 둘이 안 돼 저장하지 못했다(editor.net_play 흔들림).
 *          시작이 기동을, 끝이 종료를 표시해 구간이 늘 있다.
 */
SW_TEST_CASE( ProfilerTraceExportTest, ExitCaptureSavesWithoutAnyFrame )
{
    const sw::unique_ptr<sw::FrameProfilerSubsystem> pProfiler = sw::make_unique<sw::FrameProfilerSubsystem>(); // 칸이 많아 힙에 둔다
    const sw::AbsolutePath                           path      = sw::test::TestRunner::makeScratchPath( "exit.trace.json" );
    sw::TraceRecorder                                recorder{ *pProfiler };
    recorder.startExitCapture( path );
    const uint64 beginNanos = static_cast<uint64>( sw::MonotonicClock::now().count() );
    pProfiler->getTimeline().recordEvent( 0, beginNanos, beginNanos + 1, 0 ); // 기동 중 사건 하나 — beginFrame 은 부르지 않는다
    recorder.finishExitCapture( path );
    pProfiler->getTimeline().setRecording( false ); // 네트워크 흐름 기록자를 돌려 놓는다

    sw::string json;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, json ).has_value() );
    const sw::expected<sw::ProfilerLoadedTrace> parsed = ProfilerTraceFileTestAccess::parseTraceJSON( json );
    SW_REQUIRE_TRUE( parsed.has_value() );
    SW_EXPECT_EQUAL( sw::string( sw::ProfilerTraceFile::getProcessName() ), parsed->_meta._processName );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), parsed->_listThread.size() );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), parsed->_listThread[0]._listEvent.size() );
}

/**
 * @brief [ProfilerTraceExportTest] 느린 틱 캡처를 끄면 저장 대기를 버린다 — 링 버퍼 기록을 다른 쪽이 켜 두었어도 같다
 */
SW_TEST_CASE( ProfilerTraceExportTest, DisablingSlowCaptureDropsThePendingSave )
{
    const sw::unique_ptr<sw::FrameProfilerSubsystem> pProfiler = sw::make_unique<sw::FrameProfilerSubsystem>(); // 칸이 많아 힙에 둔다
    pProfiler->getTimeline().setRecording( true );                                                              // 캡처가 아닌 쪽이 켠 기록
    sw::TraceRecorder recorder{ *pProfiler };
    const uint64      tickNanos =2 * static_cast<uint64>( sw::constant::time::kNanosecondsPerMillisecond );
    recorder.updateSlowFrameCapture( 1, 1, 1 + tickNanos );
    SW_EXPECT_EQUAL( sw::TraceRecorder::kSlowFrameFramesAfter, TraceRecorderTestAccess::getSlowFramesUntilSave( recorder ) );

    recorder.updateSlowFrameCapture( 0, 1, 1 + tickNanos );
    SW_EXPECT_EQUAL( 0u, TraceRecorderTestAccess::getSlowFramesUntilSave( recorder ) );
    SW_EXPECT_TRUE( pProfiler->getTimeline().isRecording() ); // 남의 기록은 끄지 않는다
    SW_EXPECT_FALSE( pProfiler->isEnabled() );                // 제 요청은 놓는다
    pProfiler->getTimeline().setRecording( false );           // 네트워크 흐름 기록자를 돌려 놓는다
}

/**
 * @brief [ProfilerTraceExportTest] 끝나기 전에 내려가는 긴 기록은 기동 단계 종료가 모은 데까지 파일로 쓴다
 * @details `profile.trace record <초>` 가 끝나기 전에 프로세스가 내려가면 기록이 파일 없이 사라졌다.
 */
SW_TEST_CASE( ProfilerTraceExportTest, LaunchShutdownWritesAnOpenRecording )
{
    const sw::unique_ptr<sw::FrameProfilerSubsystem> pProfiler = sw::make_unique<sw::FrameProfilerSubsystem>(); // 칸이 많아 힙에 둔다
    sw::ProfilerLaunchSubsystem                      launch{ *pProfiler };
    const sw::AbsolutePath                           path = sw::test::TestRunner::makeScratchPath( "open.trace.json" );
    SW_REQUIRE_TRUE( launch.getTraceRecorder().startRecording( sw::Duration::fromSeconds( sw::constant::time::kSecondsPerHour ), path, 0 ).has_value() );
    const uint64 beginNanos = static_cast<uint64>( sw::MonotonicClock::now().count() );
    pProfiler->getTimeline().recordEvent( 0, beginNanos, beginNanos + 1, 0 );

    launch.shutdownSubsystem();

    SW_EXPECT_FALSE( launch.getTraceRecorder().isRecording() );
    SW_EXPECT_FALSE( pProfiler->isEnabled() ); // 프로파일러가 더 오래 산다 — 쥔 요청을 남기지 않는다
    sw::string json;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, json ).has_value() );
    const sw::expected<sw::ProfilerLoadedTrace> parsed = ProfilerTraceFileTestAccess::parseTraceJSON( json );
    SW_REQUIRE_TRUE( parsed.has_value() );
    SW_EXPECT_TRUE( parsed->_listThread.empty() == false );
}

/**
 * @brief [ProfilerTraceExportTest] 자동화 단계 사이의 되돌리기는 콘솔 명령이 켠 계측 · 링 버퍼 기록을 놓고, 다른 쪽이 쥔 요청과 켠 기록은 둔다
 * @details 결함: `gpu.timings on` 이 쥔 요청이 단계 사이에 남아 앞 단계가 켠 계측이 뒤 단계에 이어졌고, 요청만 놓은 뒤에도 `profile.trace on` 이 켠 링 버퍼 기록은 남았다.
 */
SW_TEST_CASE( ProfilerTraceExportTest, ToolStateResetReleasesOnlyCommandRequests )
{
    const sw::unique_ptr<sw::FrameProfilerSubsystem> pProfiler = sw::make_unique<sw::FrameProfilerSubsystem>(); // 칸이 많아 힙에 둔다
    sw::ProfilerLaunchSubsystem                      launch{ *pProfiler };
    launch.getCommandRequests().setGPUTimings( true );
    SW_EXPECT_TRUE( pProfiler->isEnabled() );
    launch.resetToolState();
    SW_EXPECT_FALSE( pProfiler->isEnabled() );

    launch.getCommandRequests().setTimelineRecording( true );
    SW_EXPECT_TRUE( pProfiler->isEnabled() );
    SW_EXPECT_TRUE( pProfiler->getTimeline().isRecording() );
    launch.resetToolState();
    SW_EXPECT_FALSE( pProfiler->isEnabled() );
    SW_EXPECT_FALSE( pProfiler->getTimeline().isRecording() );

    sw::FrameProfilerEnableRequest windowRequest;
    windowRequest.set( *pProfiler, true );
    pProfiler->getTimeline().setRecording( true ); // 창이 켠 기록
    launch.getCommandRequests().setTimelineRecording( true );
    launch.resetToolState();
    SW_EXPECT_TRUE( pProfiler->isEnabled() );
    SW_EXPECT_TRUE( pProfiler->getTimeline().isRecording() );
    launch.getCommandRequests().setTimelineRecording( false ); // `profile.trace off` 는 누가 켰든 끈다
    SW_EXPECT_FALSE( pProfiler->getTimeline().isRecording() );
    windowRequest.set( *pProfiler, false );
    SW_EXPECT_FALSE( pProfiler->isEnabled() );
}

/**
 * @brief [ProfilerTraceExportTest] `profile.trace record` 의 머리말 프로세스 이름은 종료 · 느린 틱 저장과 같은 `getProcessName` 이다
 * @details 개발 명령 · 측정 창 · 버그 보고 길만 "Game" 을 적어, 전용 서버 파일과 클라이언트 파일을 합치면 둘 다 "Game" 줄 묶음으로 보였다.
 */
SW_TEST_CASE( ProfilerTraceExportTest, CommandRecordingUsesTheProcessName )
{
    const sw::DevCommandRegistration* pTrace = sw::engine::EngineScopeUtil::getSubsystem<sw::DevCommandRegistrySubsystem>().findCommand( "profile.trace" );
    SW_REQUIRE_TRUE( pTrace != nullptr );
    sw::FrameProfilerSubsystem& profiler = sw::engine::EngineScopeUtil::getSubsystem<sw::FrameProfilerSubsystem>();
    const sw::AbsolutePath      path     = sw::test::TestRunner::makeScratchPath( "named.trace.json" );
    SW_REQUIRE_TRUE( sw::DevCommandRegistrySubsystemTestAccess::run( *pTrace, { "record", "3600", path.str() } ).has_value() );
    const uint64 beginNanos = static_cast<uint64>( sw::MonotonicClock::now().count() );
    profiler.getTimeline().recordEvent( 0, beginNanos, beginNanos + 1, 0 );
    sw::ProfilerLaunchSubsystem* const pLaunch = sw::engine::EngineScopeUtil::findSubsystem<sw::ProfilerLaunchSubsystem>();
    SW_REQUIRE_NOT_NULL( pLaunch );
    SW_REQUIRE_TRUE( pLaunch->getTraceRecorder().finishRecording() );

    sw::string json;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, json ).has_value() );
    const sw::expected<sw::ProfilerLoadedTrace> parsed = ProfilerTraceFileTestAccess::parseTraceJSON( json );
    SW_REQUIRE_TRUE( parsed.has_value() );
    SW_EXPECT_EQUAL( sw::string( sw::ProfilerTraceFile::getProcessName() ), parsed->_meta._processName );
}

SW_TEST_FILE_END()

#endif // !SW_SHIPPING
