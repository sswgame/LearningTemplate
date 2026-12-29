// LoadBotScheduleTest — 부하 봇의 보내기 방식(감사 O-12): 열린 루프는 기다림을 보내려던 시각부터 세고 늦게 보낸 단계의 지연을 그 시각부터 잰다,
// 닫힌 루프는 응답 뒤부터 센다, 시나리오는 `_pacing` · `_executor` 를 반드시 적는다. 도착률 실행기는 서버 속도와 무관하게 정한 속도로 봇을 띄우고 풀 밖의 도착은 버린다(가짜 시계),
// `pick` 의 비율은 자식마다 `_weight` 로 적는다. 봇 모듈(`OnlineLoadBotCore`)에 들어 `UnitTests.OnlineKits` 가 돌린다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

#include "Programs/OnlineLoadBot/LoadBot.h"
#include "Programs/OnlineLoadBot/LoadBotRunner.h"
#include "Programs/OnlineLoadBot/LoadBotScenario.h"

#include "Foundation/Network/Request/StreamMessageEndpoint.h"
#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/Transport/Stream/IStreamTransport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"
#include "Unit/Foundation/Network/LoopbackStreamNetwork.h"
#include "Unit/Programs/OnlineLoadBot/LoadBotMetricsTestAccess.h"
#include "Unit/Programs/OnlineLoadBot/LoadBotScenarioTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestLoadBotSchedule )

using namespace sw;

namespace
{
    /** @struct LoadBotTestAccess @brief `LoadBot` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LoadBotTestAccess
    {
        static constexpr const utf8* kFinishedField = "_bFinished";

        static bool isFinished( const LoadBot& self ) { return test::ReflectedFieldRead::read<uint8>( self, kFinishedField ) == SW_TRUE; }
    };

    /** @brief 시계 기준점에서 @p microseconds 뒤의 시각입니다. 아래 기대값을 마이크로초로 적으려고 둔다. */
    MonotonicNanoseconds atUs( int64 microseconds )
    {
        return MonotonicNanoseconds{} + Duration::fromMicroseconds( microseconds );
    }
    int64 toUs( MonotonicNanoseconds time )
    {
        return ( time - MonotonicNanoseconds{} ).toMicroseconds();
    }
    constexpr Duration kWait = Duration::fromMicroseconds( 1000 );

    /** @brief 띄운 봇 수입니다. 띄우지 않은 봇은 연결이 무효이고 끝나지도 않았다(`LoadBot::start` 가 연결을 얻거나 못 얻어 끝낸다). */
    int32 countLaunchedBots( const LoadBotRunner& runner )
    {
        int32 launchedCount = 0;
        for ( int32 botIndex = 0; botIndex < runner.getBotCount(); ++botIndex )
        {
            const LoadBot* pBot = runner.findBot( botIndex );
            launchedCount += pBot->getConnection().isValid() || LoadBotTestAccess::isFinished( *pBot ) ? 1 : 0;
        }
        return launchedCount;
    }

    /** @brief 도착률 시나리오(초당 10 개, 끝 대기 0, 봇 풀 4, 길이 1 초) — 단계는 로그아웃 하나다(서버가 없는 주소라 연결도 못 연다). */
    expected<LoadBotScenario> makeArrivalScenario( Duration rampUp )
    {
        expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
            R"({ "_load": { "_clients": 4, "_rampUp": 0, "_duration": 1 }, "_pacing": "open", "_executor": "constant_arrival_rate", "_arrivalRatePerSecond": 10, "_gracefulStop": 0, "_listStep": [ { "_action": "logout" } ] })" );
        if ( scenario.has_value() )
            scenario->_rampUp = rampUp;
        return scenario;
    }
} // namespace

/** @brief [LoadBotScheduleTest] 열린 루프: 응답이 기다림보다 오래 걸려도 다음 단계의 지연은 보내려던 시각부터 잰다 — 닫힌 루프는 그 시간을 지연에서 숨긴다(coordinated omission) */
SW_TEST_CASE( LoadBotScheduleTest, OpenPacingMeasuresFromTargetSendTime )
{
    LoadBotSchedule open{ LoadBotPacing::Open };
    open.start( atUs( 0 ) );
    SW_EXPECT_EQUAL( int64( 0 ), toUs( open.beginStep( atUs( 0 ) ) ) );            // 첫 요청을 0 에 보냈다
    SW_EXPECT_EQUAL( int64( 1000 ), toUs( open.addWait( kWait, atUs( 5000 ) ) ) ); // 응답은 5000 에 왔다 — 다음은 1000 에 보내려던 것이다(이미 지났다)
    SW_EXPECT_EQUAL( int64( 1000 ), toUs( open.beginStep( atUs( 5000 ) ) ) );      // 지연은 1000 부터 잰다
    SW_EXPECT_EQUAL( int64( 2000 ), toUs( open.addWait( kWait, atUs( 5200 ) ) ) ); // 보내는 간격은 서버 속도와 무관하다
    SW_EXPECT_EQUAL( int64( 2000 ), toUs( open.beginStep( atUs( 6000 ) ) ) );      // 6000 에 보냈어도 2000 에 보내려던 것이다
    SW_EXPECT_EQUAL( int64( 7000 ), toUs( open.beginStep( atUs( 7000 ) ) ) );      // 기다림 없이 이어진 단계는 실제로 보낸 시각부터다(앞 응답이 있어야 보낸다)

    LoadBotSchedule closed{ LoadBotPacing::Closed };
    closed.start( atUs( 0 ) );
    SW_EXPECT_EQUAL( int64( 0 ), toUs( closed.beginStep( atUs( 0 ) ) ) );
    SW_EXPECT_EQUAL( int64( 6000 ), toUs( closed.addWait( kWait, atUs( 5000 ) ) ) ); // 응답 뒤부터 센다
    SW_EXPECT_EQUAL( int64( 6000 ), toUs( closed.beginStep( atUs( 6000 ) ) ) );
}

/** @brief [LoadBotScheduleTest] 열린 루프에서 시각표보다 일찍 깨면(틱 간격) 실제로 보낸 시각부터 잰다 — 음수 지연이 생기지 않는다 */
SW_TEST_CASE( LoadBotScheduleTest, OpenPacingNeverAnchorsAfterTheSend )
{
    LoadBotSchedule open{ LoadBotPacing::Open };
    open.start( atUs( 100 ) );
    (void)open.beginStep( atUs( 100 ) );
    SW_EXPECT_EQUAL( int64( 1100 ), toUs( open.addWait( kWait, atUs( 300 ) ) ) );
    SW_EXPECT_EQUAL( int64( 1100 ), toUs( open.beginStep( atUs( 1100 ) ) ) );
}

/** @brief [LoadBotScheduleTest] 시나리오는 `_pacing` 을 반드시 적고(숨은 기본값 없음), 모르는 값은 거절한다 */
SW_TEST_CASE( LoadBotScheduleTest, ScenarioRequiresPacing )
{
    constexpr string_view kSteps = R"("_executor": "per_vu_iterations", "_listStep": [ { "_action": "logout" } ] })";
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, )" ).append( kSteps ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, "_pacing": "fast", )" ).append( kSteps ) ).has_value() );
    const expected<LoadBotScenario> open = LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, "_pacing": "open", )" ).append( kSteps ) );
    SW_REQUIRE_TRUE( open.has_value() );
    SW_EXPECT_TRUE( open->_pacing == LoadBotPacing::Open );
}

/** @brief [LoadBotScheduleTest] 시나리오는 부하 값(`_load` 의 봇 수 · 늘리는 시간 · 길이)을 반드시 적고, 봇 수는 1 이상이다 */
SW_TEST_CASE( LoadBotScheduleTest, ScenarioRequiresLoad )
{
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "JSONFields.ValueOutOfRange" );
    constexpr string_view kSteps = R"("_pacing": "open", "_executor": "per_vu_iterations", "_listStep": [ { "_action": "logout" } ] })";
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( "{ " ).append( kSteps ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": 0, "_rampUp": 0, "_duration": 1 }, )" ).append( kSteps ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": 2, "_rampUp": 0 }, )" ).append( kSteps ) ).has_value() );
    const expected<LoadBotScenario> loaded = LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": 2, "_rampUp": 3, "_duration": 5 }, )" ).append( kSteps ) );
    SW_REQUIRE_TRUE( loaded.has_value() );
    SW_EXPECT_EQUAL( 2, loaded->_botCount );
    SW_EXPECT_TRUE( loaded->_rampUp == Duration::fromSeconds( 3 ) );
    SW_EXPECT_TRUE( loaded->_duration == Duration::fromSeconds( 5 ) );
}

/** @brief [LoadBotScheduleTest] 시나리오는 `_executor` 를 반드시 적고, 도착률이면 속도와 끝 대기를 적는다(숨은 기본값 없음). 닫힌 모델에 속도를 적으면 오류다 */
SW_TEST_CASE( LoadBotScheduleTest, ScenarioRequiresExecutor )
{
    constexpr string_view kHead  = R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, "_pacing": "open", )";
    constexpr string_view kSteps = R"("_listStep": [ { "_action": "logout" } ] })";
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( kSteps ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"("_executor": "constant_arrival_rate", )" ).append( kSteps ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"("_executor": "per_vu_iterations", "_arrivalRatePerSecond": 5, )" ).append( kSteps ) ).has_value() );
    const expected<LoadBotScenario> arrival =
        LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"("_executor": "constant_arrival_rate", "_arrivalRatePerSecond": 5, "_gracefulStop": 100, )" ).append( kSteps ) );
    SW_REQUIRE_TRUE( arrival.has_value() );
    SW_EXPECT_TRUE( arrival->_executor == LoadBotExecutor::ConstantArrivalRate );
    SW_EXPECT_EQUAL( 5, arrival->_arrivalRatePerSecond );
    SW_EXPECT_TRUE( arrival->_gracefulStop == Duration::fromMilliseconds( 100 ) );
}

/** @brief [LoadBotScheduleTest] `pick` 의 자식은 모두 `_weight`(1 이상)를 적고, 그 밖의 단계는 `_weight` 를 적지 못한다 — 행동 비율은 데이터가 정한다 */
SW_TEST_CASE( LoadBotScheduleTest, PickRequiresWeights )
{
    constexpr string_view kHead = R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ )";
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"({ "_action": "pick", "_listStep": [ { "_action": "logout" } ] } ] })" ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"({ "_action": "pick", "_listStep": [ { "_action": "logout", "_weight": 0 } ] } ] })" ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"({ "_action": "logout", "_weight": 3 } ] })" ) ).has_value() );
    const expected<LoadBotScenario> pick = LoadBotScenarioTestAccess::loadFromDetachedText(
        string( kHead ).append( R"({ "_action": "pick", "_listStep": [ { "_action": "economy_wallet", "_weight": 3 }, { "_action": "guild_deposit", "_asset": "cur.gold", "_amount": 2, "_weight": 1 } ] } ] })" ) );
    SW_REQUIRE_TRUE( pick.has_value() );
    SW_REQUIRE_EQUAL( size_t( 2 ), pick->_listStep[0]._listStep.size() );
    SW_EXPECT_EQUAL( 3, pick->_listStep[0]._listStep[0]._weight );
    SW_EXPECT_EQUAL( int64( 2 ), pick->_listStep[0]._listStep[1].getParams<LoadBotAssetParams>()._amount );
}

/** @brief [LoadBotScheduleTest] 단계는 동작의 칸 구조체를 그대로 든다 — 음수 시간 · `_maxWait` < `_minWait` · 표 밖 로그인 방식은 읽기 오류다 */
SW_TEST_CASE( LoadBotScheduleTest, StepKeepsActionParams )
{
    // 단계의 칸은 열린 이름 목록에서 그 동작의 구조체로 읽힌다 — 범위 오류는 속성 읽기의 id 다.
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    constexpr string_view kHead = R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ )";
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"({ "_action": "wait", "_minWait": -1 } ] })" ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"({ "_action": "wait", "_minWait": 20, "_maxWait": 10 } ] })" ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"({ "_action": "wait_match", "_timeout": -1 } ] })" ) ).has_value() );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( kHead ).append( R"({ "_action": "login", "_mode": "token" } ] })" ) ).has_value() );
    const expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
        string( kHead ).append( R"({ "_action": "wait", "_minWait": 10 }, { "_action": "chat_send", "_channel": "lobby", "_text": "hi" }, { "_action": "matchmaking_queue", "_mode": "duel" } ] })" ) );
    SW_REQUIRE_TRUE( scenario.has_value() );
    SW_REQUIRE_EQUAL( size_t( 3 ), scenario->_listStep.size() );
    const LoadBotWaitParams& wait = scenario->_listStep[0].getParams<LoadBotWaitParams>();
    SW_EXPECT_TRUE( wait.getEffectiveMaxWait() == Duration::fromMilliseconds( 10 ) );
    const LoadBotChatSendParams& send = scenario->_listStep[1].getParams<LoadBotChatSendParams>();
    SW_EXPECT_EQUAL( string( "lobby" ), send._channel );
    SW_EXPECT_EQUAL( string( "hi" ), send._text );
    SW_EXPECT_EQUAL( string( "duel" ), scenario->_listStep[2].getParams<LoadBotModeParams>()._mode ); // 로그인 방식 표는 `login` 에만 걸린다
}

/** @brief [LoadBotScheduleTest] 규모 적용: 도착률 실행기는 봇 수와 도착률이 같은 비율로 바뀐다. 상한은 받고, 범위 밖 봇 수 · 정수가 아닌 도착률은 거절하고 값을 바꾸지 않는다 */
SW_TEST_CASE( LoadBotScheduleTest, ScaleChangesArrivalRateWithTheBots )
{
    expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
        R"({ "_load": { "_clients": 100, "_rampUp": 0, "_duration": 20 }, "_pacing": "open", "_executor": "constant_arrival_rate", "_arrivalRatePerSecond": 5, "_gracefulStop": 0, "_listStep": [ { "_action": "logout" } ] })" );
    SW_REQUIRE_TRUE( scenario.has_value() );
    SW_EXPECT_TRUE( scenario->scaleToBotCount( 400 ).has_value() );
    SW_EXPECT_EQUAL( 400, scenario->_botCount );
    SW_EXPECT_EQUAL( 20, scenario->_arrivalRatePerSecond );
    SW_EXPECT_TRUE( scenario->_duration == Duration::fromSeconds( 20 ) );
    for ( const int32 refusedCount : { -1, 0, 30, LoadBotScenario::kMaxBotCount + 1 } ) // 30 이면 초당 1.5 개다
    {
        SW_EXPECT_FALSE_MSG( scenario->scaleToBotCount( refusedCount ).has_value(), to_string( refusedCount ) );
    }
    SW_EXPECT_EQUAL( 400, scenario->_botCount );
    SW_EXPECT_EQUAL( 20, scenario->_arrivalRatePerSecond );
    SW_EXPECT_TRUE( scenario->scaleToBotCount( LoadBotScenario::kMaxBotCount ).has_value() );
    SW_EXPECT_EQUAL( 500, scenario->_arrivalRatePerSecond );
}

/** @brief [LoadBotScheduleTest] 규모 적용: 봇마다 한 바퀴인 실행기는 봇 수만 바뀌고, 시나리오의 `_clients` 도 같은 상한을 지킨다 */
SW_TEST_CASE( LoadBotScheduleTest, ScaleChangesOnlyTheBotsPerUser )
{
    SW_EXPECT_LOG( "JSONFields.ValueOutOfRange" );
    constexpr string_view     kSteps   = R"("_rampUp": 1, "_duration": 1 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ { "_action": "logout" } ] })";
    expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": 100, )" ).append( kSteps ) );
    SW_REQUIRE_TRUE( scenario.has_value() );
    SW_EXPECT_TRUE( scenario->scaleToBotCount( 7 ).has_value() );
    SW_EXPECT_EQUAL( 7, scenario->_botCount );
    SW_EXPECT_TRUE( scenario->_rampUp == Duration::fromSeconds( 1 ) );
    SW_EXPECT_FALSE( LoadBotScenarioTestAccess::loadFromDetachedText( string( R"({ "_load": { "_clients": )" ).append( to_string( LoadBotScenario::kMaxBotCount + 1 ) ).append( ", " ).append( kSteps ) ).has_value() );
}

/** @brief [LoadBotScheduleTest] `hasAction` 은 `repeat` · `pick` 안의 단계도 본다 — 진입점이 게임 포트를 열지 이것으로 정한다 */
SW_TEST_CASE( LoadBotScheduleTest, FindsActionsInsideNestedSteps )
{
    const expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
        R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ { "_action": "repeat", "_count": 2, "_listStep": [ { "_action": "pick", "_listStep": [ { "_action": "game_connect", "_weight": 1 } ] } ] } ] })" );
    SW_REQUIRE_TRUE( scenario.has_value() );
    SW_EXPECT_TRUE( scenario->hasAction( LoadBotAction::GameConnect ) );
    SW_EXPECT_FALSE( scenario->hasAction( LoadBotAction::GameDisconnect ) );
}

/**
 * @brief [LoadBotScheduleTest] 저장소의 봇 시나리오(`Source/Programs/OnlineLoadBot/Scenarios` 폴더의 json)가 모두 읽힌다
 * @details CTest `OnlineLoadBot.localServer` 는 smoke.json 하나만 돌린다. 나머지는 읽기 형식(동작 이름 · 칸)이 바뀌어도 손으로 부하를 돌릴 때에야 깨진 것을 알았다.
 */
SW_TEST_CASE( LoadBotScheduleTest, EveryShippedScenarioLoads )
{
    if ( ProcessRoots::get()._bSourceTree == 0 )
        SW_TEST_SKIP( "the bot scenario files live in the source tree" );
    const AbsolutePath   folder = ProcessRoots::get()._project.join( "Source/Programs/OnlineLoadBot/Scenarios" );
    vector<AbsolutePath> listFile;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( folder, {}, listFile, ScanDepth::TopOnly ) );
    uint32 loadedCount = 0;
    for ( const AbsolutePath& path : listFile )
    {
        if ( StringUtil::endsWith( path.str(), ".json" ) == false )
            continue;
        const expected<LoadBotScenario> scenario = LoadBotScenario::loadFromFile( path );
        SW_EXPECT_TRUE_MSG( scenario.has_value(), path.str() );
        if ( scenario.has_value() == false )
            continue;
        SW_EXPECT_FALSE_MSG( scenario->_listStep.empty(), path.str() );
        SW_EXPECT_TRUE_MSG( scenario->_botCount >= 1, path.str() );
        SW_EXPECT_FALSE_MSG( scenario->_name.empty(), path.str() );
        ++loadedCount;
    }
    SW_EXPECT_TRUE( loadedCount >= 8 ); // 지금 여덟 편이다 — 경로가 틀려 아무것도 읽지 않고 통과하지 않게 본다
}

/** @brief [LoadBotScheduleTest] 도착 시각표: 0 에 첫 도착, 그 뒤 1 / 속도마다 하나, 길이 안의 수(속도 × 길이)를 넘지 않는다 */
SW_TEST_CASE( LoadBotScheduleTest, ArrivalScheduleFollowsTheRate )
{
    const LoadBotArrivalSchedule schedule{ 10, Duration::fromSeconds( 2 ) }; // 초당 10 개, 2 초
    SW_EXPECT_EQUAL( int64( 20 ), schedule.getTotalCount() );
    SW_EXPECT_EQUAL( int64( 0 ), schedule.computeDueCount( Duration::fromMicroseconds( -1 ) ) );
    SW_EXPECT_EQUAL( int64( 1 ), schedule.computeDueCount( Duration::zero() ) );
    SW_EXPECT_EQUAL( int64( 1 ), schedule.computeDueCount( Duration::fromMicroseconds( 99999 ) ) );
    SW_EXPECT_EQUAL( int64( 2 ), schedule.computeDueCount( Duration::fromMilliseconds( 100 ) ) );
    SW_EXPECT_EQUAL( int64( 11 ), schedule.computeDueCount( Duration::fromSeconds( 1 ) ) );
    SW_EXPECT_EQUAL( int64( 20 ), schedule.computeDueCount( Duration::fromSeconds( 5 ) ) ); // 길이가 지나면 더 오지 않는다
}

/**
 * @brief [LoadBotScheduleTest] 도착률 실행기(가짜 시계): 응답과 무관하게 정한 속도로 봇을 띄우고, 풀(`_load._clients`)이 바닥나면 그 도착은 미루지 않고 버린 수로 센다
 * @details 서버가 없는 주소라 봇은 연결도 못 연다 — 그래도 띄우는 속도는 같다(열린 모델). 변이: 도착을 풀이 빌 때까지 미루면 버린 수가 0 이라 진다.
 */
SW_TEST_CASE( LoadBotScheduleTest, ArrivalRunnerLaunchesAtTheRate )
{
    const expected<LoadBotScenario> scenario = makeArrivalScenario( Duration::zero() );
    SW_REQUIRE_TRUE( scenario.has_value() );
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    LoadBotRunnerDesc settings;
    settings._serverAddress = NetAddress::makeLoopback( 1 );
    settings._pClock        = &clock;
    LoopbackStreamNetwork        network;
    unique_ptr<IStreamTransport> transport = network.createTransport();
    LoadBotRunner                runner;
    SW_REQUIRE_TRUE( runner.initialize( transport.get(), *scenario, settings ).has_value() );

    SW_EXPECT_EQUAL( 0, countLaunchedBots( runner ) ); // 아직 아무도 띄우지 않았다
    (void)runner.update();
    SW_EXPECT_EQUAL( 1, countLaunchedBots( runner ) ); // 0 에 첫 도착
    clock.setMilliseconds( MonotonicMilliseconds{ 250 } );
    (void)runner.update();
    SW_EXPECT_EQUAL( 3, countLaunchedBots( runner ) ); // 0 · 100 · 200
    clock.setMilliseconds( MonotonicMilliseconds{ 999 } );
    (void)runner.update();
    SW_EXPECT_EQUAL( 4, countLaunchedBots( runner ) );                           // 풀이 넷이다
    const string droppedLine = "dropped arrivals 6\n";
    const string table       = runner.getMetrics().formatTable( Duration::zero() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( table, droppedLine ), table ); // 도착 열 가운데 여섯은 버렸다
    clock.setMilliseconds( MonotonicMilliseconds{ 5000 } );
    (void)runner.update();
    const string tableAfter = runner.getMetrics().formatTable( Duration::zero() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( tableAfter, droppedLine ), tableAfter ); // 길이가 지나면 더 오지 않는다
    runner.shutdown();
}

/** @brief [LoadBotScheduleTest] 도착률 실행기는 늘리는 시간을 받지 않는다 — 받으면 그 값이 무엇을 뜻하는지 숨는다 */
SW_TEST_CASE( LoadBotScheduleTest, ArrivalRunnerRefusesRampUp )
{
    const expected<LoadBotScenario> scenario = makeArrivalScenario( Duration::fromSeconds( 1 ) );
    SW_REQUIRE_TRUE( scenario.has_value() );
    ManualClock           clock{ MonotonicMilliseconds{ 0 } };
    LoadBotRunnerDesc settings;
    settings._serverAddress = NetAddress::makeLoopback( 1 );
    settings._pClock        = &clock;
    LoopbackStreamNetwork        network;
    unique_ptr<IStreamTransport> transport = network.createTransport();
    LoadBotRunner                runner;
    SW_EXPECT_FALSE( runner.initialize( transport.get(), *scenario, settings ).has_value() );
}

/** @brief [LoadBotScheduleTest] 시나리오 뿌리 · 부하 값 · 단계 머리는 읽고 쓰고 다시 읽어도 키 · 값이 같다 */
SW_TEST_CASE( LoadBotScheduleTest, ScenarioSurvivesRewrite )
{
    FormatRoundTripTestUtil::expectJSONSurvivesRewrite( "sw::LoadBotScenarioRoot",
                                                        R"({ "_load": { "_clients": 4, "_rampUp": 2, "_duration": 0.5 }, "_seed": 7, "_region": "us", "_pacing": "open", "_executor": "constant_arrival_rate",)"
                                                        R"( "_arrivalRatePerSecond": 3, "_gracefulStop": 250, "_listStep": [ { "_action": "wait", "_weight": 2, "_seconds": 1 } ] })" );
}

/** @brief [LoadBotScheduleTest] 서버가 연결만 받고 답하지 않으면 실행 시한에 끊긴 봇마다 `run.timeout` 오류 하나다 — 갱신을 더 해도 두 번 세지 않는다 */
SW_TEST_CASE( LoadBotScheduleTest, RunLimitCountsUnfinishedBotsAsErrors )
{
    const expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
        R"({ "_load": { "_clients": 2, "_rampUp": 0, "_duration": 1 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ { "_action": "logout" } ] })" );
    SW_REQUIRE_TRUE( scenario.has_value() );
    LoopbackStreamNetwork        network;
    unique_ptr<IStreamTransport> silentTransport = network.createTransport();
    unique_ptr<IStreamTransport> botTransport    = network.createTransport();
    StreamMessageEndpoint        silentEndpoint; // 돌리지 않는다 — Hello 에 답하지 않는 서버다
    StreamTransportDesc          transportSettings;
    transportSettings._ioThreadCount = 0;
    SW_REQUIRE_TRUE( silentEndpoint.initialize( silentTransport.get(), StreamEndpointDesc{} ) );
    SW_REQUIRE_TRUE( silentTransport->initialize( &silentEndpoint, transportSettings ) );
    SW_REQUIRE_TRUE( silentTransport->listen( NetAddress::makeLoopback( 0 ) ) );

    ManualClock       clock{ MonotonicMilliseconds{ 0 } };
    LoadBotRunnerDesc settings;
    settings._serverAddress = NetAddress::makeLoopback( silentTransport->getListenPort() );
    settings._pClock        = &clock;
    LoadBotRunner runner;
    SW_REQUIRE_TRUE( runner.initialize( botTransport.get(), *scenario, settings ).has_value() );
    SW_EXPECT_TRUE( runner.update() );
    clock.setMilliseconds( MonotonicMilliseconds{ 999 } );
    SW_EXPECT_TRUE( runner.update() );
    SW_EXPECT_EQUAL( int64( 0 ), runner.getMetrics().getTotalErrorCount() );
    clock.setMilliseconds( MonotonicMilliseconds{ 1000 } );
    SW_EXPECT_FALSE( runner.update() );
    SW_EXPECT_EQUAL( int64( 2 ), LoadBotMetricsTestAccess::getErrorKeyCount( runner.getMetrics(), "run.timeout" ) );
    SW_EXPECT_FALSE( runner.update() );
    SW_EXPECT_EQUAL( int64( 2 ), runner.getMetrics().getTotalErrorCount() );
    SW_EXPECT_EQUAL( int64( 2 ), runner.getMetrics().getTotalCompletedCount() );
    runner.shutdown();
    silentTransport->shutdown();
}

/** @brief [LoadBotScheduleTest] 단계가 남았는데 서버가 연결을 닫으면 봇마다 `connection.closed` 오류 하나다 — 오류 없이 끝나면 끊긴 실행이 통과한다 */
SW_TEST_CASE( LoadBotScheduleTest, ServerCloseMidScenarioIsAnError )
{
    const expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
        R"({ "_load": { "_clients": 2, "_rampUp": 0, "_duration": 1 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ { "_action": "logout" } ] })" );
    SW_REQUIRE_TRUE( scenario.has_value() );
    LoopbackStreamNetwork        network;
    unique_ptr<IStreamTransport> silentTransport = network.createTransport();
    unique_ptr<IStreamTransport> botTransport    = network.createTransport();
    StreamMessageEndpoint        silentEndpoint; // 돌리지 않는다 — Hello 에 답하지 않는 서버다
    StreamTransportDesc          transportSettings;
    transportSettings._ioThreadCount = 0;
    SW_REQUIRE_TRUE( silentEndpoint.initialize( silentTransport.get(), StreamEndpointDesc{} ) );
    SW_REQUIRE_TRUE( silentTransport->initialize( &silentEndpoint, transportSettings ) );
    SW_REQUIRE_TRUE( silentTransport->listen( NetAddress::makeLoopback( 0 ) ) );

    ManualClock       clock{ MonotonicMilliseconds{ 0 } };
    LoadBotRunnerDesc settings;
    settings._serverAddress = NetAddress::makeLoopback( silentTransport->getListenPort() );
    settings._pClock        = &clock;
    LoadBotRunner runner;
    SW_REQUIRE_TRUE( runner.initialize( botTransport.get(), *scenario, settings ).has_value() );
    SW_EXPECT_TRUE( runner.update() ); // 연결을 건다
    SW_EXPECT_TRUE( runner.update() ); // 열렸다 — Hello 의 답을 기다린다
    SW_EXPECT_EQUAL( int64( 0 ), runner.getMetrics().getTotalErrorCount() );
    silentTransport->shutdown();
    SW_EXPECT_FALSE( runner.update() );
    SW_EXPECT_EQUAL( int64( 2 ), LoadBotMetricsTestAccess::getErrorKeyCount( runner.getMetrics(), "connection.closed" ) );
    clock.setMilliseconds( MonotonicMilliseconds{ 1000 } );
    SW_EXPECT_FALSE( runner.update() ); // 시한이 지나도 끝난 봇을 다시 세지 않는다
    SW_EXPECT_EQUAL( int64( 2 ), runner.getMetrics().getTotalErrorCount() );
    SW_EXPECT_EQUAL( int64( 2 ), runner.getMetrics().getTotalCompletedCount() );
    runner.shutdown();
}

/** @brief [LoadBotScheduleTest] 열리지 못한 연결은 `connection.failed` 오류이고, 시나리오를 다 돈 봇의 연결이 닫히는 것은 오류가 아니다 */
SW_TEST_CASE( LoadBotScheduleTest, OnlyUnfinishedBotsCountTheCloseAsAnError )
{
    // `reconnect` 는 이미 붙어 있으면 Hello 를 기다리지 않고 성공한다 — 답하지 않는 서버와도 시나리오를 다 돈다
    const expected<LoadBotScenario> scenario = LoadBotScenarioTestAccess::loadFromDetachedText(
        R"({ "_load": { "_clients": 1, "_rampUp": 0, "_duration": 1 }, "_pacing": "closed", "_executor": "per_vu_iterations", "_listStep": [ { "_action": "reconnect" } ] })" );
    SW_REQUIRE_TRUE( scenario.has_value() );
    for ( const bool bListening : { true, false } )
    {
        LoopbackStreamNetwork        network;
        unique_ptr<IStreamTransport> silentTransport = network.createTransport();
        unique_ptr<IStreamTransport> botTransport    = network.createTransport();
        StreamMessageEndpoint        silentEndpoint;
        StreamTransportDesc          transportSettings;
        transportSettings._ioThreadCount = 0;
        SW_REQUIRE_TRUE( silentEndpoint.initialize( silentTransport.get(), StreamEndpointDesc{} ) );
        SW_REQUIRE_TRUE( silentTransport->initialize( &silentEndpoint, transportSettings ) );
        if ( bListening )
            SW_REQUIRE_TRUE( silentTransport->listen( NetAddress::makeLoopback( 0 ) ) );

        ManualClock       clock{ MonotonicMilliseconds{ 0 } };
        LoadBotRunnerDesc settings;
        settings._serverAddress = NetAddress::makeLoopback( bListening ? silentTransport->getListenPort() : uint16{ 1 } );
        settings._pClock        = &clock;
        LoadBotRunner runner;
        SW_REQUIRE_TRUE( runner.initialize( botTransport.get(), *scenario, settings ).has_value() );
        for ( int32 tick = 0; tick < 4; ++tick )
        {
            (void)runner.update();
        }
        silentTransport->shutdown();
        (void)runner.update();
        SW_EXPECT_EQUAL( int64( bListening ? 0 : 1 ), runner.getMetrics().getTotalErrorCount() );
        SW_EXPECT_EQUAL( int64( bListening ? 0 : 1 ), LoadBotMetricsTestAccess::getErrorKeyCount( runner.getMetrics(), "connection.failed" ) );
        SW_EXPECT_EQUAL( int64( 1 ), runner.getMetrics().getTotalCompletedCount() );
        runner.shutdown();
    }
}

SW_TEST_FILE_END()
