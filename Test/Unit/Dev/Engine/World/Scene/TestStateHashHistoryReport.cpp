// StateHashHistoryReport — 이력 한 줄 되읽기와 거절 · 한 줄 상한, 키트 해시 줄의 기록과 이름으로 읽기.
#include "pch.h"

#include "Core/String/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/World/Scene/StateHashHistoryReport.h"

#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestStateHashHistoryReport )

using namespace sw;

namespace
{
    /** @struct StateHashHistorySubsystemTestAccess @brief `StateHashHistorySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StateHashHistorySubsystemTestAccess
    {
        static constexpr const utf8* kRecordChannels = "recordChannels";
        static constexpr const utf8* kRecord         = "record";

        static void recordChannels( StateHashHistorySubsystem& self, uint64 hostTick ) { ReflectedMethod<void( uint64 )>::call( self, kRecordChannels, hostTick ); }
        static void record( StateHashHistorySubsystem& self, uint64 tick, uint64 hash ) { ReflectedMethod<void( uint64, uint64 )>::call( self, kRecord, tick, hash ); }
    };
} // namespace

/**
 * @brief [StateHashHistoryReportTest] 이력 한 줄은 로그 머리 · 꼬리가 붙어도 되읽히고, 빈 이력은 `-` 이며, 형식이 다른 항목이 하나라도 있으면 거절한다
 * @details 에디터 Sync 탭이 클라이언트 프로세스의 표준 입력 명령 답(`state.hashline`, 로그 한 줄)에서 이력을 거두는 길이다.
 */
SW_TEST_CASE( StateHashHistoryReportTest, ALineRoundTripsInsideALogLine )
{
    const vector<StateHashSample> listSample = {
        StateHashSample{12, 0x00000000DEADBEEFull},
        StateHashSample{13, 0xFFFFFFFFFFFFFFFFull}
    };
    string line;
    SW_REQUIRE_TRUE( StateHashHistoryReport::writeReportLine( listSample, line ) );

    vector<StateHashSample>                  listParsed;
    StringBuilder<constant::buffer::kMax256> logLine;
    logLine.appendFormat( "[Info] > state.hashline 2 : %# (main.cpp:10)", line );
    SW_REQUIRE_TRUE( StateHashHistoryReport::tryParseReportLine( logLine.view(), listParsed ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listParsed.size() );
    SW_EXPECT_EQUAL( uint64( 12 ), listParsed[0]._tick );
    SW_EXPECT_EQUAL( uint64( 0x00000000DEADBEEFull ), listParsed[0]._hash );
    SW_EXPECT_EQUAL( uint64( 0xFFFFFFFFFFFFFFFFull ), listParsed[1]._hash );

    string emptyLine;
    SW_REQUIRE_TRUE( StateHashHistoryReport::writeReportLine( {}, emptyLine ) );
    SW_EXPECT_TRUE( StateHashHistoryReport::tryParseReportLine( emptyLine, listParsed ) );
    SW_EXPECT_TRUE( listParsed.empty() );

    SW_EXPECT_FALSE( StateHashHistoryReport::tryParseReportLine( "net stats only", listParsed ) );
    fixed_string<constant::buffer::kMax64> badLine;
    formatstring( badLine, "%# 12:zz,13:ff", StateHashHistoryReport::kReportLinePrefix );
    SW_EXPECT_FALSE( StateHashHistoryReport::tryParseReportLine( badLine, listParsed ) );
    SW_EXPECT_TRUE( listParsed.empty() );
}

/**
 * @brief [StateHashHistoryReportTest] 한 줄 상한(`DebugReplyLine::kMaxBytes`)을 넘는 이력은 쓰는 쪽이 오류로 멈추고, 읽는 쪽도 넘는 줄을 거절한다
 * @details 파이프 · 로그 줄 버퍼가 한 줄을 조용히 자르거나 둘로 쪼개 다음 줄과 섞는 일을 만들지 않는다. 상한 안의 줄은 그대로 쓰이고 읽힌다.
 */
SW_TEST_CASE( StateHashHistoryReportTest, ALineOverTheLimitIsAnErrorOnBothSides )
{
    SW_EXPECT_LOG( "State.ReportLineTooLong" ); // 쓰는 쪽이 멈출 때 알린다
    // 이력 한 줄: 최대 샘플 수는 상한 안에 들고, 그보다 많은 샘플은 오류다.
    vector<StateHashSample> listSample;
    for ( uint32 index = 0; index < StateHashHistoryReport::kMaxReportLineSamples; ++index )
    {
        listSample.push_back( StateHashSample{ 0xFFFFFFFFFFFFFFFFull - index, 0xFFFFFFFFFFFFFFFFull } ); // 틱 20자리
    }
    string historyLine = "stale";
    SW_REQUIRE_TRUE( StateHashHistoryReport::writeReportLine( listSample, historyLine ) );
    SW_EXPECT_TRUE( historyLine.size() <= DebugReplyLine::kMaxBytes );
    vector<StateHashSample> listParsedSample;
    SW_EXPECT_TRUE( StateHashHistoryReport::tryParseReportLine( historyLine, listParsedSample ) );
    SW_EXPECT_EQUAL( size_t( StateHashHistoryReport::kMaxReportLineSamples ), listParsedSample.size() );

    while ( listSample.size() < DebugReplyLine::kMaxBytes / 20 )
    {
        listSample.push_back( StateHashSample{ 0xFFFFFFFFFFFFFFFFull - listSample.size(), 0xFFFFFFFFFFFFFFFFull } );
    }
    SW_EXPECT_FALSE( StateHashHistoryReport::writeReportLine( listSample, historyLine ) );
    SW_EXPECT_TRUE( historyLine.empty() );
    StringBuilder<constant::buffer::kMax4096> longHistoryLine;
    longHistoryLine.appendFormat( "%# ", StateHashHistoryReport::kReportLinePrefix );
    longHistoryLine.append( string( DebugReplyLine::kMaxBytes, '1' ) );
    SW_EXPECT_FALSE( StateHashHistoryReport::tryParseReportLine( longHistoryLine.view(), listParsedSample ) );
}

namespace
{
    /** @brief 호스트 틱에 자기 번호(틱의 두 배)와 정해 둔 해시를 내는 제공자입니다. `bReady` 가 거짓이면 그 틱은 남기지 않습니다. */
    class FakeStateHashProvider final : public IStateHashProvider
    {
    public:
        uint64 _hash{ 0 };
        uint8  _bReady : 1;

        FakeStateHashProvider()
            : _bReady{ SW_TRUE }
        {
        }
        [[nodiscard]] bool trySampleStateHash( uint64 hostTick, StateHashSample& outSample ) const override
        {
            outSample = StateHashSample{ hostTick * 2, _hash };
            return _bReady;
        }
    };
} // namespace

/**
 * @brief [StateHashHistoryReportTest] 키트의 해시 줄은 이름 형식을 지키고, 호스트 틱마다 제공자의 샘플을 자기 링에 남기며, 구독이 풀려도 이력이 남고 같은 이름으로 이어 쓴다
 * @details 서버 디버깅의 키트별 해시(`destruction` · `rollback`)가 씬 해시와 같은 이력에 다른 이름으로 얹히는 길이다.
 */
SW_TEST_CASE( StateHashHistoryReportTest, KitChannelsRecordPerHostTickAndKeepHistoryAfterTheSubscriptionEnds )
{
    SW_EXPECT_LOG( "State.ChannelTaken" );   // 같은 줄의 두 번째 주인
    SW_EXPECT_LOG( "State.ChannelInvalid" ); // 이름 규칙 밖
    SW_EXPECT_TRUE( StateHashHistorySubsystem::isValidChannelName( "destruction" ) );
    SW_EXPECT_TRUE( StateHashHistorySubsystem::isValidChannelName( "rollback.p1-a_2" ) );
    SW_EXPECT_FALSE( StateHashHistorySubsystem::isValidChannelName( "" ) );
    SW_EXPECT_FALSE( StateHashHistorySubsystem::isValidChannelName( "Has Space" ) );
    SW_EXPECT_FALSE( StateHashHistorySubsystem::isValidChannelName( "scene" ) ); // 씬 줄의 이름이다

    StateHashHistorySubsystem history;
    history.setCapacity( 4 );
    FakeStateHashProvider provider;
    provider._hash = 0xAAu;
    {
        Subscription subscription = history.registerChannel( "destruction", &provider );
        SW_REQUIRE_TRUE( subscription.isActive() );
        {
            FakeStateHashProvider other;
            SW_EXPECT_FALSE( history.registerChannel( "destruction", &other ).isActive() );
            SW_EXPECT_FALSE( history.registerChannel( "Bad Name", &other ).isActive() );
        }
        StateHashHistorySubsystemTestAccess::recordChannels( history, 1 );
        provider._hash = 0xBBu;
        StateHashHistorySubsystemTestAccess::recordChannels( history, 2 );
        provider._bReady = SW_FALSE;
        StateHashHistorySubsystemTestAccess::recordChannels( history, 3 ); // 제공자가 남길 것이 없다고 하면 그 틱은 비어 있다
        provider._bReady = SW_TRUE;
        StateHashHistorySubsystemTestAccess::recordChannels( history, 4 );

        vector<StateHashSample> list;
        StateHashHistoryReport::collect( history, "destruction", 0, 10, list );
        SW_REQUIRE_EQUAL( size_t( 3 ), list.size() );
        SW_EXPECT_EQUAL( uint64( 2 ), list[0]._tick ); // 호스트 틱 1 의 두 배
        SW_EXPECT_EQUAL( uint64( 0xAAu ), list[0]._hash );
        SW_EXPECT_EQUAL( uint64( 8 ), list[2]._tick );
        StateHashSample latest;
        SW_REQUIRE_TRUE( StateHashHistoryReport::tryGetLatest( history, "destruction", latest ) );
        SW_EXPECT_EQUAL( uint64( 8 ), latest._tick );
    }
    // 구독이 풀려도 줄과 이력은 남고, 새 샘플은 더 이상 쌓이지 않는다.
    StateHashHistorySubsystemTestAccess::recordChannels( history, 5 );
    vector<StateHashSample> listAfterRelease;
    StateHashHistoryReport::collect( history, "destruction", 0, 10, listAfterRelease );
    SW_EXPECT_EQUAL( size_t( 3 ), listAfterRelease.size() );
    vector<string> listName;
    StateHashHistoryReport::collectChannelNames( history, listName );
    SW_REQUIRE_EQUAL( size_t( 1 ), listName.size() );
    SW_EXPECT_TRUE( listName[0] == "destruction" );
    SW_EXPECT_TRUE( StateHashHistoryReport::hasChannel( history, "scene" ) );
    SW_EXPECT_FALSE( StateHashHistoryReport::hasChannel( history, "rollback" ) );

    // 같은 이름으로 다시 등록하면 그 줄을 이어 쓴다.
    Subscription again = history.registerChannel( "destruction", &provider );
    SW_REQUIRE_TRUE( again.isActive() );
    StateHashHistorySubsystemTestAccess::recordChannels( history, 6 );
    StateHashHistoryReport::collect( history, "destruction", 0, 10, listAfterRelease );
    SW_EXPECT_EQUAL( size_t( 4 ), listAfterRelease.size() );
}

/**
 * @brief [StateHashHistoryReportTest] 개수 인자가 32 비트를 넘어도 남은 샘플을 모두 준다.
 *        결함이면 `state.hashes 0 4294967296` 의 개수가 u32 로 좁혀져 0 이 되고, 이력이 있는데 빈 답이 나왔다
 */
SW_TEST_CASE( StateHashHistoryReportTest, CountAbove32BitsCollectsEverySample )
{
    StateHashHistorySubsystem history;
    history.setCapacity( 4 );
    StateHashHistorySubsystemTestAccess::record( history, 1, 0x11u );
    StateHashHistorySubsystemTestAccess::record( history, 2, 0x22u );
    StateHashHistorySubsystemTestAccess::record( history, 3, 0x33u );
    constexpr uint64 kCount = uint64{ 1 } << 32;

    vector<StateHashSample> listScene;
    StateHashHistoryReport::collect( history, StateHashHistorySubsystem::kSceneChannelName, 0, kCount, listScene );
    SW_REQUIRE_EQUAL( size_t( 3 ), listScene.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), listScene[0]._tick );
    SW_EXPECT_EQUAL( uint64( 3 ), listScene[2]._tick );

    vector<StateHashSample> listFrom;
    StateHashHistoryReport::collect( history, StateHashHistorySubsystem::kSceneChannelName, 2, kCount + 1, listFrom );
    SW_EXPECT_EQUAL( size_t( 2 ), listFrom.size() );
}

SW_TEST_FILE_END()
