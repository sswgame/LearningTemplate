#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirector.h"
#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Time/FixedStepTestRun.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAIDirector )

using namespace sw;

namespace
{
    /** @struct AIDirectorTestAccess @brief `AIDirector` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AIDirectorTestAccess
    {
        static constexpr const utf8* kComputeBlockMask = "computeBlockMask";

        static AIDirectorBlockReason computeBlockMask( const AIDirector& self, int32 poolIndex, int32 encounterIndex ) { return test::ReflectedMethod<AIDirectorBlockReason( int32, int32 )>::call( self, kComputeBlockMask, poolIndex, encounterIndex ); }
    };

    /** @brief 쌓기 → 절정 → 쉼을 도는 프로필과 감독, 받은 이벤트입니다. */
    struct DirectorFixture
    {
        static constexpr const utf8* kProfileXML = R"(<AIDirector startPhase="BuildUp">
  <Intensity max="1" decayPerSecond="0.5" decayDelay="1">
    <Signal id="hit" type="Impulse" scale="0.1" max="0.5" combat="true"/>
    <Signal id="near" type="Rate" scale="0.1" max="0.2"/>
    <Signal id="low" type="Level" scale="0.3"/>
  </Intensity>
  <Phase id="BuildUp" spawnScale="1">
    <Exit to="Peak" intensityAbove="0.8"/>
    <Exit to="Peak" minTime="90"/>
  </Phase>
  <Phase id="Peak" spawnScale="2"><Exit to="Relax" minTime="5"/></Phase>
  <Phase id="Relax" spawnScale="0" rewardScale="2"><Exit to="BuildUp" intensityBelow="0.25" calmFor="2" minTime="3"/></Phase>
  <Pool id="horde" trigger="PhaseEnter" phase="Peak" picks="2">
    <Encounter id="swarm" effect="Horde" count="6" scale="1.5"/>
  </Pool>
  <Pool id="ambient" trigger="Interval" interval="10" pacing="Relax">
    <Encounter id="stranger" cooldown="100"/>
  </Pool>
  <Pool id="supplies" type="Reward" trigger="Budget" perMinute="60" maxBudget="4" need="low" needScale="1" pacing="Relax">
    <Encounter id="ammo" cost="3"/>
  </Pool>
</AIDirector>)";

        AIDirectorProfile       _profile;
        AIDirector              _director;
        vector<AIDirectorEvent> _listEvent;

        explicit DirectorFixture( uint32 seed = 7 )
        {
            SW_REQUIRE_TRUE( _profile.loadFromDetachedText( kProfileXML, "DirectorTest" ) );
            _director.initialize( &_profile, nullptr, seed );
        }

        void run( float32 seconds, float32 step = 0.1f )
        {
            test::FixedStepTestRun::run( seconds, step, [this, step]()
            { _director.update( step ); } );
            _director.pollEvents( _listEvent );
        }

        int32 count( AIDirectorEventType type, const utf8* pID ) const
        {
            const hashed_string id( pID );
            int32               total = 0;
            for ( const AIDirectorEvent& event : _listEvent )
            {
                total += event._type == type && event._id == id ? 1 : 0;
            }
            return total;
        }

        void spike() { (void)_director.getBuiltinIntensityModel().addSignal( hashed_string( "hit" ), 100.0f ); }

        static vector<uint8> save( const AIDirector& director )
        {
            return StateBytesTestUtil::computeStateBytes( director );
        }
    };

    /** @brief 단일 풀 프로필을 읽는 도우미입니다. */
    struct DirectorProfileTestUtil
    {
        static string makePoolProfile( string_view poolXML )
        {
            StringBuilder<constant::buffer::kMax1024> text;
            text.appendFormat( "<AIDirector startPhase=\"A\"><Phase id=\"A\"><Exit to=\"B\" minTime=\"1000\"/></Phase><Phase id=\"B\"/>%#</AIDirector>", poolXML );
            return text.toString();
        }
    };
} // namespace

/** @brief [AIDirectorTest] 무한대 · NaN 걸음은 흘리지 않는다 — 결함이면 시계가 NaN 이 되어 시간 조건을 단 길이 다시는 열리지 않았다 */
SW_TEST_CASE( AIDirectorTest, NonFiniteStepDoesNotAdvance )
{
    DirectorFixture fixture;
    fixture._director.update( std::numeric_limits<float32>::quiet_NaN() );
    fixture._director.update( std::numeric_limits<float32>::infinity() );
    SW_EXPECT_EQUAL( 0.0f, fixture._director.getTime() );
    fixture.run( 1.0f );
    SW_EXPECT_NEAR( 1.0f, fixture._director.getTime(), 1.0e-3f );
}

// ---- 긴장도 모델 ----

/**
 * @brief [AIDirectorIntensityTest] NaN · 무한대 신호와 걸음은 받지 않는다 — 모델은 감독 밖(게임 코드)에서도 직접 불린다
 * @details 결함: NaN 신호가 clamp 를 지나 스트레스가 NaN 으로 눌러앉고, 긴장도 조건을 단 단계가 다시 열리지 않았다. 변이: 유한 검사를 지우면 스트레스가 바뀐다.
 */
SW_TEST_CASE( AIDirectorIntensityTest, NonFiniteSignalsAndStepsAreRefused )
{
    DirectorFixture               fixture;
    AIDirectorIntensityModel& model = fixture._director.getBuiltinIntensityModel();
    SW_EXPECT_FALSE( model.addSignal( hashed_string( "hit" ), std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_FALSE( model.setSignal( hashed_string( "near" ), std::numeric_limits<float32>::infinity() ) );
    model.update( std::numeric_limits<float32>::quiet_NaN() );
    SW_EXPECT_EQUAL( 0.0f, model.getStress() );
}

SW_TEST_CASE( AIDirectorIntensityTest, ImpulseCapsAndDecaysAfterTheDelay )
{
    DirectorFixture               fixture;
    AIDirectorIntensityModel& model = fixture._director.getBuiltinIntensityModel();
    SW_EXPECT_FALSE( model.addSignal( hashed_string( "nothing" ), 1.0f ) );
    SW_EXPECT_FALSE( model.addSignal( hashed_string( "near" ), 1.0f ) ); // Rate 는 setSignal 이다
    SW_EXPECT_FALSE( model.setSignal( hashed_string( "hit" ), 1.0f ) );  // Impulse 는 addSignal 이다

    SW_REQUIRE_TRUE( model.addSignal( hashed_string( "hit" ), 2.0f ) );
    SW_EXPECT_NEAR( 0.2f, model.getIntensity(), 1.0e-4f ); // 2 x scale 0.1
    SW_REQUIRE_TRUE( model.addSignal( hashed_string( "hit" ), 100.0f ) );
    SW_EXPECT_NEAR( 0.7f, model.getIntensity(), 1.0e-4f ); // 한 번에 최대 0.5 만 더한다
    SW_REQUIRE_TRUE( model.getCalmSeconds().has_value() );
    SW_EXPECT_NEAR( 0.0f, *model.getCalmSeconds(), 1.0e-4f );

    model.update( 1.0f ); // 지연 안이라 식지 않는다
    SW_EXPECT_NEAR( 0.7f, model.getIntensity(), 1.0e-4f );
    model.update( 0.5f ); // 지연을 넘긴 뒤 0.5 초만 식는다
    SW_EXPECT_NEAR( 0.45f, model.getIntensity(), 1.0e-4f );
    model.update( 10.0f );
    SW_EXPECT_NEAR( 0.0f, model.getIntensity(), 1.0e-4f );
}

SW_TEST_CASE( AIDirectorIntensityTest, RateAccumulatesAndLevelIsAFloor )
{
    DirectorFixture               fixture;
    AIDirectorIntensityModel& model = fixture._director.getBuiltinIntensityModel();
    SW_REQUIRE_TRUE( model.addSignal( hashed_string( "hit" ), 1.0f ) ); // 싸움 신호가 평온 시계를 되돌려 식기 지연 안에 든다
    SW_REQUIRE_TRUE( model.setSignal( hashed_string( "near" ), 100.0f ) );
    model.update( 0.5f ); // 초당 최대 0.2
    SW_EXPECT_NEAR( 0.2f, model.getStress(), 1.0e-4f );
    SW_REQUIRE_TRUE( model.setSignal( hashed_string( "near" ), 0.0f ) );

    SW_REQUIRE_TRUE( model.setSignal( hashed_string( "low" ), 3.0f ) );
    SW_EXPECT_NEAR( 0.9f, model.getIntensity(), 1.0e-4f ); // 바닥이 스트레스보다 크다
    SW_EXPECT_NEAR( 3.0f, model.getSignal( hashed_string( "low" ) ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, model.getSignal( hashed_string( "nothing" ) ), 0.0f );

    model.reset();
    SW_EXPECT_NEAR( 0.0f, model.getStress(), 0.0f );
    SW_EXPECT_NEAR( 0.0f, model.getSignal( hashed_string( "low" ) ), 0.0f );
}

// ---- 단계 ----

SW_TEST_CASE( AIDirectorPhaseTest, ExitsFollowIntensityTimeAndCalmAndCountCycles )
{
    DirectorFixture fixture;
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "BuildUp" ) );
    fixture.run( 1.0f );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "BuildUp" ) ); // 긴장도가 낮고 시간도 안 찼다

    fixture.spike();
    fixture.spike();
    fixture.run( 0.1f );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "Peak" ) );
    SW_EXPECT_NEAR( 0.0f, fixture._director.getPhaseTime(), 0.11f );
    SW_EXPECT_EQUAL( 0, fixture._director.getCycle() );

    fixture.run( 5.1f );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "Relax" ) );

    fixture.run( 2.5f );
    fixture.spike(); // 시간이 차도 싸움 뒤 2 초가 지나기 전에는 쉼에서 나가지 못한다
    fixture.run( 1.0f );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "Relax" ) );
    fixture.run( 3.0f );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "BuildUp" ) );
    SW_EXPECT_EQUAL( 1, fixture._director.getCycle() ); // 시작 단계로 돌아왔다
}

SW_TEST_CASE( AIDirectorPhaseTest, SecondExitIsATimeLimit )
{
    DirectorFixture fixture;
    fixture.run( 89.0f, 1.0f );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "BuildUp" ) );
    fixture.run( 2.0f, 1.0f );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "Peak" ) );
}

SW_TEST_CASE( AIDirectorPhaseTest, ForcePhaseAndNegativeTimeAndRestart )
{
    DirectorFixture fixture;
    SW_EXPECT_FALSE( fixture._director.forcePhase( hashed_string( "Nothing" ) ) );
    SW_REQUIRE_TRUE( fixture._director.forcePhase( hashed_string( "Relax" ) ) );
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "Relax" ) );

    const float32 time = fixture._director.getTime();
    fixture._director.update( -1.0f );
    SW_EXPECT_NEAR( time, fixture._director.getTime(), 0.0f );

    fixture.run( 1.0f );
    fixture._director.restart();
    SW_EXPECT_TRUE( fixture._director.getPhase() == hashed_string( "BuildUp" ) );
    SW_EXPECT_NEAR( 0.0f, fixture._director.getTime(), 0.0f );
    SW_EXPECT_EQUAL( 0, fixture._director.getCycle() );
}

SW_TEST_CASE( AIDirectorPhaseTest, NoProfileDoesNothing )
{
    AIDirector director;
    director.update( 1.0f );
    SW_EXPECT_EQUAL( -1, director.getPhaseIndex() );
    SW_EXPECT_TRUE( director.getPhase().empty() );
    SW_EXPECT_FALSE( director.forcePhase( hashed_string( "A" ) ) );
}

// ---- 풀 ----

SW_TEST_CASE( AIDirectorPoolTest, PhaseEnterPicksOnEntryWithDataValues )
{
    DirectorFixture fixture;
    SW_REQUIRE_TRUE( fixture._director.forcePhase( hashed_string( "Peak" ) ) );
    fixture.run( 0.1f );
    SW_EXPECT_EQUAL( 2, fixture.count( AIDirectorEventType::Encounter, "swarm" ) ); // picks = 2
    for ( const AIDirectorEvent& event : fixture._listEvent )
    {
        if ( event._type != AIDirectorEventType::Encounter )
            continue;
        SW_EXPECT_TRUE( event._source == hashed_string( "horde" ) );
        SW_EXPECT_EQUAL( 6, event._count );
        SW_EXPECT_NEAR( 1.5f, event._scale, 0.0f );
    }
}

SW_TEST_CASE( AIDirectorPoolTest, IntervalPoolRunsOnlyInItsPacingAndRespectsCooldown )
{
    DirectorFixture fixture;
    fixture.run( 30.0f, 1.0f ); // 쌓기 단계에는 돌지 않는다
    SW_EXPECT_EQUAL( 0, fixture.count( AIDirectorEventType::Encounter, "stranger" ) );

    SW_REQUIRE_TRUE( fixture._director.forcePhase( hashed_string( "Relax" ) ) );
    (void)fixture._director.getBuiltinIntensityModel().setSignal( hashed_string( "low" ), 3.0f ); // 긴장도를 잡아 쉼에 머문다
    fixture.run( 11.0f, 1.0f );
    SW_EXPECT_EQUAL( 1, fixture.count( AIDirectorEventType::Encounter, "stranger" ) );
    fixture.run( 30.0f, 1.0f ); // 항목 쿨다운 100 초 동안 다시 나오지 않는다
    SW_EXPECT_EQUAL( 1, fixture.count( AIDirectorEventType::Encounter, "stranger" ) );

    const int32                 poolIndex = fixture._director.findPoolIndex( hashed_string( "ambient" ) ).value();
    const AIDirectorBlockReason mask      = AIDirectorTestAccess::computeBlockMask( fixture._director, poolIndex, 0 );
    SW_EXPECT_TRUE( EnumUtil::hasAnyFlag( mask, AIDirectorBlockReason::Cooldown ) );
    SW_EXPECT_FALSE( fixture._director.findPoolIndex( hashed_string( "nothing" ) ).has_value() );
}

SW_TEST_CASE( AIDirectorPoolTest, BudgetPoolPaysCostAndScalesWithPhaseAndNeed )
{
    DirectorFixture fixture;
    SW_REQUIRE_TRUE( fixture._director.forcePhase( hashed_string( "Relax" ) ) );
    AIDirectorIntensityModel& model     = fixture._director.getBuiltinIntensityModel();
    const int32               poolIndex = fixture._director.findPoolIndex( hashed_string( "supplies" ) ).value();

    (void)model.setSignal( hashed_string( "low" ), 2.0f ); // 필요 2 → 배율 1 + 1 x 2 = 3, 단계 보상 배율 2, 초당 1 예산
    fixture._director.update( 0.1f );
    SW_EXPECT_NEAR( 0.6f, fixture._director.getPoolBudget( poolIndex ), 1.0e-3f );

    fixture.run( 0.5f, 0.1f ); // 3.6 에 닿기 전 3 을 넘는 순간 낸다
    SW_EXPECT_EQUAL( 1, fixture.count( AIDirectorEventType::Reward, "ammo" ) );
    SW_EXPECT_TRUE( fixture._director.getPoolBudget( poolIndex ) < 3.0f );
    for ( const AIDirectorEvent& event : fixture._listEvent )
    {
        if ( event._type == AIDirectorEventType::Reward )
            SW_EXPECT_NEAR( 3.0f, event._cost, 0.0f );
    }
    SW_EXPECT_NEAR( 0.0f, fixture._director.getPoolBudget( 99 ), 0.0f );
}

SW_TEST_CASE( AIDirectorPoolTest, BlockMaskNamesEveryReason )
{
    const string      xml = DirectorProfileTestUtil::makePoolProfile( R"(<Pool id="p" trigger="Budget" maxBudget="1" pacing="A">
    <Encounter id="free"/>
    <Encounter id="weightless" weight="0"/>
    <Encounter id="onlyB" pacing="B"/>
    <Encounter id="capped" maxCount="0"/>
    <Encounter id="late" minCycle="1"/>
    <Encounter id="wait" minTime="50"/>
    <Encounter id="tense" minIntensity="0.5"/>
    <Encounter id="forest" areas="Forest"/>
    <Encounter id="expensive" cost="9"/>
  </Pool>)" );
    AIDirectorProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml, "DirectorTest" ) );
    AIDirector director;
    director.initialize( &profile, nullptr, 1 );

    SW_EXPECT_EQUAL( AIDirectorBlockReason::None, AIDirectorTestAccess::computeBlockMask( director, 0, 0 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Weight, AIDirectorTestAccess::computeBlockMask( director, 0, 1 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Pacing, AIDirectorTestAccess::computeBlockMask( director, 0, 2 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::MaxCount, AIDirectorTestAccess::computeBlockMask( director, 0, 3 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Cycle, AIDirectorTestAccess::computeBlockMask( director, 0, 4 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Time, AIDirectorTestAccess::computeBlockMask( director, 0, 5 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Intensity, AIDirectorTestAccess::computeBlockMask( director, 0, 6 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Area, AIDirectorTestAccess::computeBlockMask( director, 0, 7 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Cost, AIDirectorTestAccess::computeBlockMask( director, 0, 8 ) );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Weight, AIDirectorTestAccess::computeBlockMask( director, 9, 0 ) ); // 없는 풀
    SW_EXPECT_EQUAL( AIDirectorBlockReason::Weight, AIDirectorTestAccess::computeBlockMask( director, 0, 99 ) );

    AIDirector::Context context;
    context._listAreaTag.push_back( hashed_string( "Forest" ) );
    director.setContext( context );
    SW_EXPECT_EQUAL( AIDirectorBlockReason::None, AIDirectorTestAccess::computeBlockMask( director, 0, 7 ) );
}

SW_TEST_CASE( AIDirectorPoolTest, MaxCountStopsAPoolForTheRun )
{
    const string      xml = DirectorProfileTestUtil::makePoolProfile( R"(<Pool id="p" trigger="Interval" interval="1"><Encounter id="once" maxCount="2"/></Pool>)" );
    AIDirectorProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml, "DirectorTest" ) );
    AIDirector director;
    director.initialize( &profile, nullptr, 1 );
    vector<AIDirectorEvent> listEvent;
    for ( int32 frame = 0; frame < 20; ++frame )
    {
        director.update( 1.0f );
    }
    director.pollEvents( listEvent );
    int32 picks = 0;
    for ( const AIDirectorEvent& event : listEvent )
    {
        picks += event._type == AIDirectorEventType::Encounter ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 2, picks );
}

// 긴 멈춤 한 번이 밀린 틱을 한꺼번에 쏟지 않는다.
SW_TEST_CASE( AIDirectorPoolTest, LongFrameIsCappedPerUpdate )
{
    const string      xml = DirectorProfileTestUtil::makePoolProfile( R"(<Pool id="p" trigger="Interval" interval="1"><Encounter id="tick"/></Pool>)" );
    AIDirectorProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( xml, "DirectorTest" ) );
    AIDirector director;
    director.initialize( &profile, nullptr, 1 );
    director.update( 500.0f );
    vector<AIDirectorEvent> listEvent;
    director.pollEvents( listEvent );
    int32 picks = 0;
    for ( const AIDirectorEvent& event : listEvent )
    {
        picks += event._type == AIDirectorEventType::Encounter ? 1 : 0;
    }
    SW_EXPECT_EQUAL( AIDirector::kMaxPicksPerUpdate, picks );
}

// ---- 결정성과 상태 ----

SW_TEST_CASE( AIDirectorStateTest, SameSeedSameInputsSameHash )
{
    DirectorFixture first( 11 );
    DirectorFixture second( 11 );
    first.spike();
    second.spike();
    first.run( 40.0f );
    second.run( 40.0f );
    SW_EXPECT_EQUAL( first._director.computeStateHash(), second._director.computeStateHash() );

    second.spike();
    second.run( 0.1f );
    SW_EXPECT_TRUE( first._director.computeStateHash() != second._director.computeStateHash() );
}

SW_TEST_CASE( AIDirectorStateTest, StateRoundTripsAndContinuesTheSameWay )
{
    DirectorFixture fixture;
    fixture.spike();
    fixture.spike();
    fixture.run( 7.0f );
    const vector<uint8> listSaved = DirectorFixture::save( fixture._director );

    DirectorFixture restored;
    Archive     reading( listSaved.data(), listSaved.size() );
    SW_REQUIRE_TRUE( restored._director.readState( reading ) );
    SW_EXPECT_EQUAL( fixture._director.computeStateHash(), restored._director.computeStateHash() );
    SW_EXPECT_TRUE( restored._director.getPhase() == fixture._director.getPhase() );

    fixture.run( 20.0f );
    restored.run( 20.0f );
    SW_EXPECT_EQUAL( fixture._director.computeStateHash(), restored._director.computeStateHash() );
}

SW_TEST_CASE( AIDirectorStateTest, BadBytesLeaveTheDirectorAlone )
{
    SW_EXPECT_LOG( "StateIO.ReflectedLayoutChanged" ); // 칸 배치가 다른 바이트를 거절하는 것이 이 테스트가 보려는 동작이다
    DirectorFixture fixture;
    fixture.run( 1.0f );
    const vector<uint8> listSaved = DirectorFixture::save( fixture._director );

    DirectorFixture target;
    target.run( 3.0f );
    const uint64 before = target._director.computeStateHash();

    Archive truncated( listSaved.data(), listSaved.size() - 1 );
    SW_EXPECT_FALSE( target._director.readState( truncated ) );

    vector<uint8> listBadLayout = listSaved; // 리플렉션 머리(판 uint32 + 칸 배치 해시)의 해시 첫 바이트
    listBadLayout[sizeof( uint32 )] ^= 0xff;
    Archive badLayout( listBadLayout.data(), listBadLayout.size() );
    SW_EXPECT_FALSE( target._director.readState( badLayout ) );
    SW_EXPECT_EQUAL( before, target._director.computeStateHash() );

    AIDirector empty; // 프로필 없는 감독은 읽지 않는다
    Archive    noProfile( listSaved.data(), listSaved.size() );
    SW_EXPECT_FALSE( empty.readState( noProfile ) );
}

// 결함: 시간 · 순환 · 예산 · 스트레스의 범위를 보지 않아 음수 순환이나 상한을 넘는 예산을 그대로 받았다.
SW_TEST_CASE( AIDirectorStateTest, OutOfRangeValuesAreRefused )
{
    DirectorFixture fixture;
    fixture.run( 1.0f );
    Archive                  scratch;
    AIDirectorIntensityModel model;
    AIDirectorIntensityDef   def;
    def._max = 1.0f;
    model.initialize( &def );

    // 모델은 리플렉션 본문뿐이다 — 끝이 스트레스, 평온 시간(optional — 원소 수 uint32 뒤 원소, 싸운 적 없는 모델은 0 개)이다(신호 목록이 앞에 있어 끝에서 센다).
    const vector<uint8> listModel  = StateBytesTestUtil::computeStateBytes( model );
    const size_t        calmAt     = listModel.size() - sizeof( uint32 );
    const size_t        stressAt   = calmAt - sizeof( float32 );
    vector<uint8>       listStress = listModel; // 스트레스 2 — 상한 1 을 넘는다
    SW_REQUIRE_TRUE( StateBytesTestUtil::overwrite( listStress, stressAt, 2.0f ) );
    Archive reading( listStress.data(), listStress.size() );
    SW_EXPECT_FALSE( model.readState( reading ) );

    vector<uint8> listCalm = listModel; // 평온 시간 하나를 붙이고 그 값을 음수로 둔다
    SW_REQUIRE_TRUE( StateBytesTestUtil::overwrite( listCalm, calmAt, uint32{ 1 } ) );
    listCalm.resize( listCalm.size() + sizeof( float32 ) );
    SW_REQUIRE_TRUE( StateBytesTestUtil::overwrite( listCalm, listModel.size(), -1.0f ) );
    Archive readingCalm( listCalm.data(), listCalm.size() );
    SW_EXPECT_FALSE( model.readState( readingCalm ) );
    // 같은 자리에 범위 안 값을 두면 읽힌다. 자리를 잘못 짚어 다른 칸을 깨서 거절된 것이 아님을 보인다
    vector<uint8> listStressOk = listModel;
    SW_REQUIRE_TRUE( StateBytesTestUtil::overwrite( listStressOk, stressAt, 0.5f ) );
    Archive readingStressOk( listStressOk.data(), listStressOk.size() );
    SW_EXPECT_TRUE( model.readState( readingStressOk ) );
    vector<uint8> listCalmOk = listCalm;
    SW_REQUIRE_TRUE( StateBytesTestUtil::overwrite( listCalmOk, listModel.size(), 1.0f ) );
    Archive readingCalmOk( listCalmOk.data(), listCalmOk.size() );
    SW_EXPECT_TRUE( model.readState( readingCalmOk ) );
    SW_EXPECT_TRUE( model.getCalmSeconds().has_value() );

    Archive untouched( listModel.data(), listModel.size() ); // 고치지 않은 바이트는 읽힌다 — 위 거절이 칸 값 때문임을 보인다
    SW_EXPECT_TRUE( model.readState( untouched ) );

    // 감독은 리플렉션 본문뿐이다 — 마지막 칸이 순환이다. 순환을 음수로 바꾼다.
    vector<uint8> listFixture = DirectorFixture::save( fixture._director );
    SW_REQUIRE_EQUAL( StateBytesTestUtil::computeReflectedBytes( fixture._director ), listFixture.size() );
    const size_t  cycleAt     = listFixture.size() - sizeof( int32 );
    vector<uint8> listCycleOk = listFixture; // 순환 0 은 읽힌다
    SW_REQUIRE_TRUE( StateBytesTestUtil::overwrite( listCycleOk, cycleAt, int32{ 0 } ) );
    DirectorFixture targetOk;
    Archive     fixtureOk( listCycleOk.data(), listCycleOk.size() );
    SW_EXPECT_TRUE( targetOk._director.readState( fixtureOk ) );
    SW_REQUIRE_TRUE( StateBytesTestUtil::overwrite( listFixture, cycleAt, int32{ -1 } ) );
    DirectorFixture target;
    Archive     brokenArchive( listFixture.data(), listFixture.size() );
    SW_EXPECT_FALSE( target._director.readState( brokenArchive ) );
}

// ---- 프로필 ----

SW_TEST_CASE( AIDirectorProfileTest, RefusesBrokenData )
{
    SW_EXPECT_LOG( "AIDirectorProfile.PhaseDeclaredTwice" );
    SW_EXPECT_LOG( "AIDirectorProfile.PoolNoEncounter" );
    SW_EXPECT_LOG( "AIDirectorProfile.PoolTriggeredPhaseEnter" );
    SW_EXPECT_LOG( "AIDirectorProfile.PoolWaitsUnknownPhase" );
    SW_EXPECT_LOG( "AIDirectorProfile.PoolListsTwice" );
    {
        AIDirectorProfile profile;
        SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<AIDirector startPhase="A"><Phase id="A"/><Phase id="A"/></AIDirector>)", "DirectorTest" ) );
    }
    {
        AIDirectorProfile profile;
        SW_EXPECT_FALSE( profile.loadFromDetachedText( DirectorProfileTestUtil::makePoolProfile( R"(<Pool id="p" trigger="Interval"/>)" ), "DirectorTest" ) );
    }
    {
        AIDirectorProfile profile;
        SW_EXPECT_FALSE( profile.loadFromDetachedText( DirectorProfileTestUtil::makePoolProfile( R"(<Pool id="p" trigger="PhaseEnter"><Encounter id="e"/></Pool>)" ), "DirectorTest" ) );
    }
    {
        AIDirectorProfile profile;
        SW_EXPECT_FALSE( profile.loadFromDetachedText( DirectorProfileTestUtil::makePoolProfile( R"(<Pool id="p" trigger="PhaseEnter" phase="Z"><Encounter id="e"/></Pool>)" ), "DirectorTest" ) );
    }
    {
        AIDirectorProfile profile;
        SW_EXPECT_FALSE( profile.loadFromDetachedText( DirectorProfileTestUtil::makePoolProfile( R"(<Pool id="p" trigger="Interval"><Encounter id="e"/><Encounter id="e"/></Pool>)" ), "DirectorTest" ) );
    }
}

SW_TEST_CASE( AIDirectorProfileTest, CollectsEveryEncounterIDOnce )
{
    DirectorFixture           fixture;
    vector<hashed_string> listID;
    fixture._profile.collectEncounterIDs( listID );
    SW_EXPECT_EQUAL( size_t( 3 ), listID.size() );
    SW_EXPECT_EQUAL( 1, fixture._profile.findPhaseIndex( hashed_string( "Peak" ) ).value() );
    SW_EXPECT_FALSE( fixture._profile.findPhaseIndex( hashed_string( "Nothing" ) ).has_value() );
    SW_EXPECT_EQUAL( 2, fixture._profile.getIntensity().findSignalIndex( hashed_string( "low" ) ).value() );
}

/**
 * @brief [AIDirectorProfileTest] 같은 경로는 GameFramework 모듈 캐시의 같은 객체이고, 다시 읽으면 쥔 쪽(감독)은 옛 프로필을 지키며 다시 받은 쪽은 새 프로필을 받는지 검증
 * @details 감독이 국면 · 풀 번호로 읽으므로 떼어 낸다(`Detach`) — 한 판은 받은 객체로 끝까지 돈다.
 */
SW_TEST_CASE( AIDirectorProfileTest, SharedCacheGivesOneObjectAndReloadDetaches )
{
    const test::ScopedScratchDomain domain;
    const string                    id = test::ScopedScratchDomain::makeID( "arena.director.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "arena.director.xml" ), DirectorFixture::kProfileXML ).has_value() );

    const shared_ptr<const AIDirectorProfile> pHeld  = SharedAssetCache<AIDirectorProfile>::load( id ).snapshot();
    const shared_ptr<const AIDirectorProfile> pAgain = SharedAssetCache<AIDirectorProfile>::load( id ).snapshot();
    SW_REQUIRE_TRUE( pHeld != nullptr );
    SW_EXPECT_TRUE( pHeld.get() == pAgain.get() );
    const optional<int32> peak = pHeld->findPhaseIndex( hashed_string( "Peak" ) );
    SW_REQUIRE_TRUE( peak.has_value() );
    SW_EXPECT_NEAR( 2.0f, pHeld->getPhases()[static_cast<size_t>( *peak )]._spawnScale, 0.0001f );

    string       changed = DirectorFixture::kProfileXML;
    const size_t at      = changed.find( "<Phase id=\"Peak\" spawnScale=\"2\">" );
    SW_REQUIRE_TRUE( at != string::npos );
    changed.replace( at, string_view( "<Phase id=\"Peak\" spawnScale=\"2\">" ).size(), "<Phase id=\"Peak\" spawnScale=\"3\">" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "arena.director.xml" ), changed ).has_value() );
    SW_REQUIRE_TRUE( SharedAssetCache<AIDirectorProfile>::reloadShared( id ) );
    SW_EXPECT_NEAR( 2.0f, pHeld->getPhases()[static_cast<size_t>( *peak )]._spawnScale, 0.0001f ); // 쥔 쪽은 옛 객체 그대로(Detach)

    const shared_ptr<const AIDirectorProfile> pFresh = SharedAssetCache<AIDirectorProfile>::load( id ).snapshot();
    SW_REQUIRE_TRUE( pFresh != nullptr );
    SW_EXPECT_TRUE( pFresh.get() != pHeld.get() );
    SW_EXPECT_NEAR( 3.0f, pFresh->getPhases()[static_cast<size_t>( *peak )]._spawnScale, 0.0001f );
}

/**
 * @brief [AIDirectorStateTest] 판을 이어 가며 프로필을 바꾸면 국면 · 시계가 그대로 이어지고, 구조(풀 수)가 바뀐 프로필은 거절하고 옛 프로필과 상태로 되돌리는지 검증
 * @details 핫 리로드가 떼어 낸 새 객체를 슈터 게임 모드가 판 도중에 받는 길이다(`AIDirector::rebindProfile`).
 */
SW_TEST_CASE( AIDirectorStateTest, RebindProfileContinuesTheRun )
{
    DirectorFixture fixture;
    fixture.run( 20.0f );
    const hashed_string phaseBefore = fixture._director.getPhase();
    const float32       timeBefore  = fixture._director.getTime();

    string       tuned = DirectorFixture::kProfileXML;
    const size_t at    = tuned.find( "<Phase id=\"Peak\" spawnScale=\"2\">" );
    SW_REQUIRE_TRUE( at != string::npos );
    tuned.replace( at, string_view( "<Phase id=\"Peak\" spawnScale=\"2\">" ).size(), "<Phase id=\"Peak\" spawnScale=\"3\">" );
    AIDirectorProfile tunedProfile;
    SW_REQUIRE_TRUE( tunedProfile.loadFromDetachedText( tuned, "DirectorTest" ) );
    SW_REQUIRE_TRUE( fixture._director.rebindProfile( &tunedProfile ) );
    SW_EXPECT_TRUE( fixture._director.getProfile() == &tunedProfile );
    SW_EXPECT_TRUE( fixture._director.getPhase() == phaseBefore );
    SW_EXPECT_NEAR( timeBefore, fixture._director.getTime(), 0.0001f );

    // 풀이 하나 더 있는 프로필은 번호를 이을 수 없다 — 거절하고 쥔 프로필과 상태로 되돌린다.
    string       reshaped = DirectorFixture::kProfileXML;
    const size_t endAt    = reshaped.find( "</AIDirector>" );
    SW_REQUIRE_TRUE( endAt != string::npos );
    reshaped.insert( endAt, "<Pool id=\"extra\" trigger=\"Interval\" interval=\"10\"><Encounter id=\"lurker\"/></Pool>\n" );
    AIDirectorProfile reshapedProfile;
    SW_REQUIRE_TRUE( reshapedProfile.loadFromDetachedText( reshaped, "DirectorTest" ) );
    const uint64 hashBefore = fixture._director.computeStateHash();
    SW_EXPECT_FALSE( fixture._director.rebindProfile( &reshapedProfile ) );
    SW_EXPECT_TRUE( fixture._director.getProfile() == &tunedProfile );
    SW_EXPECT_EQUAL( hashBefore, fixture._director.computeStateHash() );
}

/**
 * @brief [AIDirectorStateTest] 결함: 읽기 검사가 단계 · 풀 · 항목의 수만 견주어, 차례만 바뀐 프로필이 상태를 받고 다른 단계 · 풀에 붙었다 — 차례가 바뀌면 거절하고 옛 프로필로 잇는다
 * @details 변이: 구조 키에서 단계 · 풀 가운데 하나의 id 를 빼면 그 줄이 진다.
 */
SW_TEST_CASE( AIDirectorStateTest, RebindProfileRefusesAReorderedProfile )
{
    DirectorFixture fixture;
    fixture.run( 20.0f );
    const hashed_string phaseBefore = fixture._director.getPhase();
    const uint64        hashBefore  = fixture._director.computeStateHash();

    // 줄 하나를 끝(`</AIDirector>` 앞)으로 옮긴다 — 수는 그대로이고 차례만 바뀐다
    const auto expectRefused = [&]( string_view from, string_view to )
    {
        string       reordered = DirectorFixture::kProfileXML;
        const size_t beginAt   = reordered.find( from );
        const size_t endAt     = reordered.find( to, beginAt );
        SW_REQUIRE_TRUE( beginAt != string::npos && endAt != string::npos );
        const string moved = reordered.substr( beginAt, endAt - beginAt );
        reordered.erase( beginAt, moved.size() );
        reordered.insert( reordered.find( "</AIDirector>" ), moved );
        AIDirectorProfile profile;
        SW_REQUIRE_TRUE( profile.loadFromDetachedText( reordered, "DirectorTest" ) );
        SW_EXPECT_FALSE( fixture._director.rebindProfile( &profile ) );
        SW_EXPECT_TRUE( fixture._director.getProfile() == &fixture._profile );
        SW_EXPECT_TRUE( fixture._director.getPhase() == phaseBefore );
        SW_EXPECT_EQUAL( hashBefore, fixture._director.computeStateHash() );
    };
    expectRefused( "<Phase id=\"BuildUp\"", "<Phase id=\"Peak\"" );
    expectRefused( "<Pool id=\"horde\"", "<Pool id=\"ambient\"" );
}

/** @brief [AIDirectorPoolTest] 항목의 `effect` 는 사건에 그대로 실린다 — 게임은 항목 id 가 아니라 이 낱말로 할 일을 고르고, 적지 않은 항목은 빈 글이다 */
SW_TEST_CASE( AIDirectorPoolTest, PickCarriesTheEffectWord )
{
    DirectorFixture fixture;
    SW_REQUIRE_TRUE( fixture._director.forcePhase( hashed_string( "Peak" ) ) );
    fixture.run( 0.1f );
    int32 encounterCount = 0;
    for ( const AIDirectorEvent& event : fixture._listEvent )
    {
        if ( event._type != AIDirectorEventType::Encounter )
            continue;
        ++encounterCount;
        SW_EXPECT_TRUE( event._effect == hashed_string( "Horde" ) );
    }
    SW_EXPECT_EQUAL( 2, encounterCount );
    SW_REQUIRE_FALSE( fixture._profile.getPools().empty() );
    SW_EXPECT_TRUE( fixture._profile.getPools()[1]._listEncounter[0]._effect.empty() ); // ambient 의 stranger — 적지 않았다
}

SW_TEST_FILE_END()
