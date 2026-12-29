// GameObjectHash · StateHashHistorySubsystem 의 글 형식 — 이력 한 줄 · 오브젝트 목록(여러 줄 · 틱 · 한 줄 판) 되읽기와 거절, 한 줄 상한, 키트 해시 줄.
#include "pch.h"
#include "Core/String/fixed_string.h"

#include "Core/Log/DebugReplyLine.h"
#include "Core/String/StringBuilder.h"

#include "Engine/World/Scene/GameObjectHash.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct StateHashHistorySubsystemTestAccess @brief `StateHashHistorySubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StateHashHistorySubsystemTestAccess
    {
        static void recordChannels( StateHashHistorySubsystem& self, uint64 hostTick ) { self.recordChannels( hostTick ); }
        static void record( StateHashHistorySubsystem& self, uint64 tick, uint64 hash ) { self.record( tick, hash ); }
    };

    /** @struct GameObjectHashTestAccess @brief `GameObjectHash` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameObjectHashTestAccess
    {
        static bool parseObjectReport( string_view text, vector<GameObjectHash>& outObjects ) { return GameObjectHash::parseObjectReport( text, outObjects ); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestStateHashReportLine )

using namespace sw;

/**
 * @brief [StateHashReportLineTest] 이력 한 줄은 로그 머리 · 꼬리가 붙어도 되읽히고, 빈 이력은 `-` 이며, 형식이 다른 항목이 하나라도 있으면 거절한다
 * @details 에디터 Sync 탭이 클라이언트 프로세스의 표준 입력 명령 답(`state.hashline`, 로그 한 줄)에서 이력을 거두는 길이다.
 */
SW_TEST_CASE( StateHashReportLineTest, ALineRoundTripsInsideALogLine )
{
    const vector<StateHashSample> samples = {
        StateHashSample{12, 0x00000000DEADBEEFull},
        StateHashSample{13, 0xFFFFFFFFFFFFFFFFull}
    };
    string line;
    SW_REQUIRE_TRUE( StateHashHistorySubsystem::writeReportLine( samples, line ) );

    vector<StateHashSample>                  parsedList;
    StringBuilder<constant::buffer::kMax256> logLine;
    logLine.appendFormat( "[Info] > state.hashline 2 : %# (main.cpp:10)", line );
    SW_REQUIRE_TRUE( StateHashHistorySubsystem::tryParseReportLine( logLine.view(), parsedList ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), parsedList.size() );
    SW_EXPECT_EQUAL( uint64( 12 ), parsedList[0]._tick );
    SW_EXPECT_EQUAL( uint64( 0x00000000DEADBEEFull ), parsedList[0]._hash );
    SW_EXPECT_EQUAL( uint64( 0xFFFFFFFFFFFFFFFFull ), parsedList[1]._hash );

    string emptyLine;
    SW_REQUIRE_TRUE( StateHashHistorySubsystem::writeReportLine( {}, emptyLine ) );
    SW_EXPECT_TRUE( StateHashHistorySubsystem::tryParseReportLine( emptyLine, parsedList ) );
    SW_EXPECT_TRUE( parsedList.empty() );

    SW_EXPECT_FALSE( StateHashHistorySubsystem::tryParseReportLine( "net stats only", parsedList ) );
    fixed_string<constant::buffer::kMax64> badLine;
    formatTruncated( badLine, "%# 12:zz,13:ff", StateHashHistorySubsystem::kReportLinePrefix );
    SW_EXPECT_FALSE( StateHashHistorySubsystem::tryParseReportLine( badLine, parsedList ) );
    SW_EXPECT_TRUE( parsedList.empty() );
}

/**
 * @brief [StateHashReportLineTest] 오브젝트별 해시 글은 이름에 공백이 있어도 되읽히고, 두 목록에서 다른 오브젝트의 이름만 짚으며, 형식이 다른 글은 거절한다
 * @details 어긋난 틱에서 두 프로세스의 `state.objects` 답을 견줘 어느 오브젝트가 다른지 찾는 길이다(서버 디버깅 S7 의 어긋난 오브젝트 짚기).
 */
SW_TEST_CASE( StateHashReportLineTest, DifferingObjectsAreNamed )
{
    const vector<GameObjectHash> leftList = {
        GameObjectHash{       "Door", 0x1111ull},
        GameObjectHash{       "Hero", 0x2222ull},
        GameObjectHash{"Spawn Point", 0x3333ull}
    };
    string text;
    GameObjectHash::writeObjectReport( leftList, text );
    vector<GameObjectHash> parsedList;
    SW_REQUIRE_TRUE( GameObjectHashTestAccess::parseObjectReport( text, parsedList ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), parsedList.size() );
    SW_EXPECT_TRUE( parsedList[2]._name == "Spawn Point" );
    SW_EXPECT_EQUAL( uint64( 0x3333ull ), parsedList[2]._hash );

    vector<string> names;
    SW_EXPECT_FALSE( GameObjectHash::tryGetDifferingObjects( leftList, parsedList, names ) );
    SW_EXPECT_TRUE( names.empty() );

    // Hero 의 해시가 다르고, Door 는 한쪽에만 있다.
    vector<GameObjectHash> rightList = leftList;
    rightList[1]._hash                = 0x9999ull;
    rightList.erase( rightList.begin() );
    SW_EXPECT_TRUE( GameObjectHash::tryGetDifferingObjects( leftList, rightList, names ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), names.size() );
    SW_EXPECT_TRUE( names[0] == "Door" );
    SW_EXPECT_TRUE( names[1] == "Hero" );

    SW_EXPECT_FALSE( GameObjectHashTestAccess::parseObjectReport( "not a hash line\n", parsedList ) );
    SW_EXPECT_TRUE( parsedList.empty() );
}

/**
 * @brief [StateHashReportLineTest] 리플레이 요약(`appendDigest`)과 재생 쪽 목록을 견주면 해시가 다른 오브젝트 · 재생에만 있는 오브젝트는 이름으로,
 *        기록에만 있는 오브젝트는 `#<이름 해시>` 로 짚고, 항목 크기의 배수가 아닌 요약은 거절한다
 */
SW_TEST_CASE( StateHashReportLineTest, ADigestNamesTheObjectsThatDiffer )
{
    const vector<GameObjectHash> recordedList = {
        GameObjectHash{  "Door", 0x1111ull},
        GameObjectHash{  "Hero", 0x2222ull},
        GameObjectHash{"Sentry", 0x3333ull}
    };
    vector<uint8> digest;
    GameObjectHash::appendDigest( recordedList, digest );
    SW_REQUIRE_EQUAL( recordedList.size() * GameObjectHash::kDigestEntryBytes, digest.size() );

    vector<string> names;
    SW_EXPECT_TRUE( GameObjectHash::tryGetDifferingFromDigest( digest, recordedList, names ) );
    SW_EXPECT_TRUE( names.empty() );

    // Hero 의 해시가 다르고, Door 는 기록에만, Turret 은 재생에만 있다.
    vector<GameObjectHash> replayedList = recordedList;
    replayedList[1]._hash                = 0x9999ull;
    replayedList.erase( replayedList.begin() );
    replayedList.push_back( GameObjectHash{ "Turret", 0x4444ull } );
    SW_EXPECT_TRUE( GameObjectHash::tryGetDifferingFromDigest( digest, replayedList, names ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), names.size() );
    SW_EXPECT_TRUE( names[0].size() == 9 && names[0][0] == '#' ); // 기록에만 있는 Door 는 이름을 모른다
    SW_EXPECT_TRUE( names[1] == "Hero" );
    SW_EXPECT_TRUE( names[2] == "Turret" );

    digest.pop_back();
    SW_EXPECT_FALSE( GameObjectHash::tryGetDifferingFromDigest( digest, recordedList, names ) );
    SW_EXPECT_TRUE( names.empty() );
}

/**
 * @brief [StateHashReportLineTest] 틱을 단 오브젝트 목록은 틱과 함께 되읽히고, 틱 머리가 없거나 숫자가 아니면 거절한다
 */
SW_TEST_CASE( StateHashReportLineTest, ATickedObjectReportRoundTripsAndRejectsAMissingTick )
{
    const vector<GameObjectHash> objects = {
        GameObjectHash{"Door", 0x1111ull},
        GameObjectHash{"Hero", 0x2222ull}
    };
    string text;
    GameObjectHash::writeTickedObjectReport( 42, objects, text );
    uint64                  tick = 0;
    vector<GameObjectHash> parsedList;
    SW_REQUIRE_TRUE( GameObjectHash::parseTickedObjectReport( text, tick, parsedList ) );
    SW_EXPECT_EQUAL( uint64( 42 ), tick );
    SW_REQUIRE_EQUAL( size_t( 2 ), parsedList.size() );
    SW_EXPECT_TRUE( parsedList[1]._name == "Hero" );

    string plain;
    GameObjectHash::writeObjectReport( objects, plain );
    SW_EXPECT_FALSE( GameObjectHash::parseTickedObjectReport( plain, tick, parsedList ) );
    SW_EXPECT_FALSE( GameObjectHash::parseTickedObjectReport( "tick x\n", tick, parsedList ) );
    SW_EXPECT_TRUE( parsedList.empty() );
}

/**
 * @brief [StateHashReportLineTest] 한 줄 판 오브젝트 목록은 공백 · 쉼표 · 콜론 · 퍼센트가 든 이름도 로그 꼬리가 붙은 채 되읽히고, 항목이 틀리면 거절한다
 * @details 표준 입력 명령의 답은 로그 한 줄로만 나가므로(클라이언트 칸이 이 길로 읽는다) 여러 줄 판을 쓸 수 없다.
 */
SW_TEST_CASE( StateHashReportLineTest, AnObjectLineRoundTripsAwkwardNamesInsideALogLine )
{
    const vector<GameObjectHash> objects = {
        GameObjectHash{ "Door 1", 0x1111ull},
        GameObjectHash{"a,b:c%d", 0x2222ull}
    };
    string line;
    SW_REQUIRE_TRUE( GameObjectHash::writeObjectReportLine( 42, objects, line ) );
    SW_EXPECT_TRUE( line.find( '\n' ) == string::npos );
    uint64                                   tick = 0;
    vector<GameObjectHash>                  parsedList;
    StringBuilder<constant::buffer::kMax256> logLine;
    logLine.appendFormat( "[12:00:00][Info] %# (client)", line );
    SW_REQUIRE_TRUE( GameObjectHash::tryParseObjectReportLine( logLine.view(), tick, parsedList ) );
    SW_EXPECT_EQUAL( uint64( 42 ), tick );
    SW_REQUIRE_EQUAL( size_t( 2 ), parsedList.size() );
    SW_EXPECT_TRUE( parsedList[0]._name == "Door 1" && parsedList[0]._hash == 0x1111ull );
    SW_EXPECT_TRUE( parsedList[1]._name == "a,b:c%d" && parsedList[1]._hash == 0x2222ull );

    SW_REQUIRE_TRUE( GameObjectHash::writeObjectReportLine( 7, {}, line ) );
    SW_REQUIRE_TRUE( GameObjectHash::tryParseObjectReportLine( line, tick, parsedList ) );
    SW_EXPECT_TRUE( parsedList.empty() );
    SW_EXPECT_EQUAL( uint64( 7 ), tick );

    SW_EXPECT_FALSE( GameObjectHash::tryParseObjectReportLine( "no prefix 1 2", tick, parsedList ) );
    fixed_string<constant::buffer::kMax64> badLine;
    formatTruncated( badLine, "%# 5 zz:Door", GameObjectHash::kObjectReportLinePrefix );
    SW_EXPECT_FALSE( GameObjectHash::tryParseObjectReportLine( badLine, tick, parsedList ) );
    fixed_string<constant::buffer::kMax64> badNameLine;
    formatTruncated( badNameLine, "%# 5 00000000000000aa:Do%%2", GameObjectHash::kObjectReportLinePrefix );
    SW_EXPECT_FALSE( GameObjectHash::tryParseObjectReportLine( badNameLine, tick, parsedList ) );
    SW_EXPECT_TRUE( parsedList.empty() );
}

/**
 * @brief [StateHashReportLineTest] 한 줄 상한(`DebugReplyLine::kMaxBytes`)을 넘는 목록은 쓰는 쪽이 오류로 멈추고, 읽는 쪽도 넘는 줄을 거절한다
 * @details 파이프 · 로그 줄 버퍼가 한 줄을 조용히 자르거나 둘로 쪼개 다음 줄과 섞는 일을 만들지 않는다. 상한 안의 줄은 그대로 쓰이고 읽힌다.
 */
SW_TEST_CASE( StateHashReportLineTest, ALineOverTheLimitIsAnErrorOnBothSides )
{
    SW_EXPECT_LOG( "State.ReportLineTooLong" ); // 쓰는 쪽이 멈출 때 알린다(오브젝트 줄 · 이력 줄)
    // 오브젝트 하나가 `<16자리>:<이름>,` — 이름 8 글자면 26 바이트다.
    vector<GameObjectHash> objects;
    for ( size_t index = 0; index < DebugReplyLine::kMaxBytes / 26 + 8; ++index )
    {
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "Obj%#", 10000 + index );
        objects.push_back( GameObjectHash{ textBuilder.toString(), index } );
    }
    string line = "stale";
    SW_EXPECT_FALSE( GameObjectHash::writeObjectReportLine( 1, objects, line ) );
    SW_EXPECT_TRUE( line.empty() ); // 반쯤 쓴 줄을 남기지 않는다

    // 상한 안의 목록은 쓰이고 되읽힌다.
    objects.resize( 20 );
    SW_REQUIRE_TRUE( GameObjectHash::writeObjectReportLine( 1, objects, line ) );
    SW_EXPECT_TRUE( line.size() <= DebugReplyLine::kMaxBytes );
    uint64                  tick = 0;
    vector<GameObjectHash> parsedList;
    SW_EXPECT_TRUE( GameObjectHash::tryParseObjectReportLine( line, tick, parsedList ) );
    SW_EXPECT_EQUAL( size_t( 20 ), parsedList.size() );

    // 읽는 쪽: 같은 상수를 넘는 줄(유효한 항목이라도)은 거절한다.
    string tooLong( GameObjectHash::kObjectReportLinePrefix );
    tooLong += " 1 ";
    while ( tooLong.size() <= DebugReplyLine::kMaxBytes )
    {
        tooLong += "00000000000000aa:Door,";
    }
    tooLong.pop_back();
    SW_EXPECT_FALSE( GameObjectHash::tryParseObjectReportLine( tooLong, tick, parsedList ) );
    SW_EXPECT_TRUE( parsedList.empty() );

    // 이력 한 줄: 최대 샘플 수는 상한 안에 들고, 그보다 많은 샘플은 오류다.
    vector<StateHashSample> samples;
    for ( uint32 index = 0; index < StateHashHistorySubsystem::kMaxReportLineSamples; ++index )
    {
        samples.push_back( StateHashSample{ 0xFFFFFFFFFFFFFFFFull - index, 0xFFFFFFFFFFFFFFFFull } ); // 틱 20자리
    }
    string historyLine = "stale";
    SW_REQUIRE_TRUE( StateHashHistorySubsystem::writeReportLine( samples, historyLine ) );
    SW_EXPECT_TRUE( historyLine.size() <= DebugReplyLine::kMaxBytes );
    vector<StateHashSample> parsedSamples;
    SW_EXPECT_TRUE( StateHashHistorySubsystem::tryParseReportLine( historyLine, parsedSamples ) );
    SW_EXPECT_EQUAL( size_t( StateHashHistorySubsystem::kMaxReportLineSamples ), parsedSamples.size() );

    while ( samples.size() < DebugReplyLine::kMaxBytes / 20 )
    {
        samples.push_back( StateHashSample{ 0xFFFFFFFFFFFFFFFFull - samples.size(), 0xFFFFFFFFFFFFFFFFull } );
    }
    SW_EXPECT_FALSE( StateHashHistorySubsystem::writeReportLine( samples, historyLine ) );
    SW_EXPECT_TRUE( historyLine.empty() );
    StringBuilder<constant::buffer::kMax4096> longHistoryLine;
    longHistoryLine.appendFormat( "%# ", StateHashHistorySubsystem::kReportLinePrefix );
    longHistoryLine.append( string( DebugReplyLine::kMaxBytes, '1' ) );
    SW_EXPECT_FALSE( StateHashHistorySubsystem::tryParseReportLine( longHistoryLine.view(), parsedSamples ) );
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
 * @brief [StateHashReportLineTest] 키트의 해시 줄은 이름 형식을 지키고, 호스트 틱마다 제공자의 샘플을 자기 링에 남기며, 구독이 풀려도 이력이 남고 같은 이름으로 이어 쓴다
 * @details 서버 디버깅 S7 의 키트별 해시(`destruction` · `rollback`)가 씬 해시와 같은 이력에 다른 이름으로 얹히는 길이다.
 */
SW_TEST_CASE( StateHashReportLineTest, KitChannelsRecordPerHostTickAndKeepHistoryAfterTheSubscriptionEnds )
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
        history.collectChannel( "destruction", 0, 10, list );
        SW_REQUIRE_EQUAL( size_t( 3 ), list.size() );
        SW_EXPECT_EQUAL( uint64( 2 ), list[0]._tick ); // 호스트 틱 1 의 두 배
        SW_EXPECT_EQUAL( uint64( 0xAAu ), list[0]._hash );
        SW_EXPECT_EQUAL( uint64( 8 ), list[2]._tick );
        StateHashSample latest;
        SW_REQUIRE_TRUE( history.tryGetLatestChannel( "destruction", latest ) );
        SW_EXPECT_EQUAL( uint64( 8 ), latest._tick );
    }
    // 구독이 풀려도 줄과 이력은 남고, 새 샘플은 더 이상 쌓이지 않는다.
    StateHashHistorySubsystemTestAccess::recordChannels( history, 5 );
    vector<StateHashSample> afterReleases;
    history.collectChannel( "destruction", 0, 10, afterReleases );
    SW_EXPECT_EQUAL( size_t( 3 ), afterReleases.size() );
    vector<string> names;
    history.collectChannelNames( names );
    SW_REQUIRE_EQUAL( size_t( 1 ), names.size() );
    SW_EXPECT_TRUE( names[0] == "destruction" );
    SW_EXPECT_TRUE( history.hasChannel( "scene" ) );
    SW_EXPECT_FALSE( history.hasChannel( "rollback" ) );

    // 같은 이름으로 다시 등록하면 그 줄을 이어 쓴다.
    Subscription again = history.registerChannel( "destruction", &provider );
    SW_REQUIRE_TRUE( again.isActive() );
    StateHashHistorySubsystemTestAccess::recordChannels( history, 6 );
    history.collectChannel( "destruction", 0, 10, afterReleases );
    SW_EXPECT_EQUAL( size_t( 4 ), afterReleases.size() );
}

/**
 * @brief [StateHashReportLineTest] 개수 인자가 32 비트를 넘어도 남은 샘플을 모두 준다.
 *        결함이면 `state.hashes 0 4294967296` 의 개수가 u32 로 좁혀져 0 이 되고, 이력이 있는데 빈 답이 나왔다
 */
SW_TEST_CASE( StateHashReportLineTest, CountAbove32BitsCollectsEverySample )
{
    StateHashHistorySubsystem history;
    history.setCapacity( 4 );
    StateHashHistorySubsystemTestAccess::record( history, 1, 0x11u );
    StateHashHistorySubsystemTestAccess::record( history, 2, 0x22u );
    StateHashHistorySubsystemTestAccess::record( history, 3, 0x33u );
    constexpr uint64 kCount = uint64{ 1 } << 32;

    vector<StateHashSample> scenes;
    history.collectChannel( StateHashHistorySubsystem::kSceneChannelName, 0, kCount, scenes );
    SW_REQUIRE_EQUAL( size_t( 3 ), scenes.size() );
    SW_EXPECT_EQUAL( uint64( 1 ), scenes[0]._tick );
    SW_EXPECT_EQUAL( uint64( 3 ), scenes[2]._tick );

    vector<StateHashSample> fromList;
    history.collect( 2, kCount + 1, fromList );
    SW_EXPECT_EQUAL( size_t( 2 ), fromList.size() );
}

SW_TEST_FILE_END()
