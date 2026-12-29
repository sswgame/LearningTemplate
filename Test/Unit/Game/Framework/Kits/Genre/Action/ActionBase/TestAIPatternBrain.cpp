#include "pch.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternBrain.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternDef.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestAIPatternBrain )

// AIPatternBrainTest — 적 패턴 상태 기계: 들어선 프레임은 넘어가지 않음, 시간 · 가까움 · 맞음 전이와 그 경계, 한 번만 쏘기, 시작 상태 없음 거절(폴백 결함), 상태 왕복과 깨진 바이트. 패턴 원소 읽기의 거절도 본다(nogpu).

namespace
{
    constexpr const utf8* kBrainXML = R"(<AIPatternTest>
  <Pattern id="gunner" start="patrol">
    <State id="patrol" frames="3" next="shoot" onNear="aim" near="5" moveX="1" onHit="stagger"/>
    <State id="aim" frames="2" next="shoot"/>
    <State id="shoot" frames="1" next="patrol" fire="true" fireSpeed="9" attack="true"/>
    <State id="stagger" frames="2" next="patrol"/>
  </Pattern>
  <Pattern id="guard" start="watch">
    <State id="watch" frames="2" next="rest" onNear="watch" near="1"/>
    <State id="rest" frames="1"/>
  </Pattern>
</AIPatternTest>)";

    const sw::hashed_string kPatrol{ "patrol" };
    const sw::hashed_string kAim{ "aim" };
    const sw::hashed_string kShoot{ "shoot" };
    const sw::hashed_string kStagger{ "stagger" };
    const sw::hashed_string kWatch{ "watch" };
    const sw::hashed_string kRest{ "rest" };

    constexpr float32 kBrainFar       = 100.0f;
    constexpr float32 kBrainTolerance = 1.0e-5f;

    /** @brief 패턴만 든 카탈로그입니다. 키트 하나를 빌리지 않고 공용 층의 읽기(`AIPatternDef::readXML`)만으로 두뇌를 세운다. */
    class AIPatternTestCatalog : public sw::XMLCatalog<AIPatternTestCatalog>
    {
    public:
        static constexpr const utf8* kXMLRootName = "AIPatternTest";

        sw::GameCatalog<sw::AIPatternDef> _patternCatalog{};

        sw::XMLElementReadResult loadRoot( const sw::XMLCatalogRoot& root, sw::ValidationContext& context )
        {
            using Element                        = sw::XMLCatalogElement<AIPatternTestCatalog>;
            static constexpr Element kArrElement[] = {
                Element::of<&AIPatternTestCatalog::loadPattern>( "Pattern" ),
            };
            return sw::XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        }

    private:
        bool loadPattern( const sw::XMLNode& node, sw::ValidationContext& context )
        {
            auto [pattern, bPatternRead] = sw::AIPatternDef::readXML( node, context );
            return bPatternRead && sw::GameDataXML::addUnique( pattern, context, _patternCatalog );
        }
    };

    struct AIPatternBrainTestUtil
    {
        /** @brief 지금 상태에서 지난 프레임입니다(`_stateFrame` 은 `PROPERTY( RuntimeState )` 칸). */
        static int32 getStateFrame( const sw::AIPatternBrain& brain ) { return sw::test::ReflectedFieldRead::read<int32>( brain, "_stateFrame" ); }

        /** @brief `AIPatternBrain::writeState` 와 같은 모양의 바이트입니다. 리플렉션 머리는 정상 `writeState` 바이트에서 가져온다 — 손으로 짜면 다른 이유로 거절되어 거짓 통과한다. */
        static void writeBrainBytes( sw::Archive& outArchive, const sw::AIPatternBrain& headerSource, const sw::hashed_string& patternID, const sw::hashed_string& stateID, int32 frame, int32 facing,
                                     uint8 bEntered )
        {
            sw::StateBytesTestUtil::appendHeader( outArchive, headerSource );
            outArchive << int32{ 0 }; // `_phaseCount` — 선언 순서대로 쓴다
            outArchive << frame;
            outArchive << facing;
            outArchive << bEntered;
            sw::StateIO::writeName( outArchive, patternID );
            sw::StateIO::writeName( outArchive, stateID );
        }
    };
} // namespace

/**
 * @brief [AIPatternBrainTest] 순찰은 들어선 프레임을 포함해 `frames` 만큼 보인 뒤 사격으로 가고, 쏘는 것은 들어선 한 프레임뿐이며, 들어선 프레임에는 바로 넘어가지 않는다
 */
SW_TEST_CASE( AIPatternBrainTest, TimeAdvancesAndFiresOnEnteringOnly )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain brain{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( brain.initialize( *catalog._patternCatalog.find( sw::hashed_string( "gunner" ) ) ) );
    SW_EXPECT_EQUAL( kPatrol, brain.getStateID() );

    sw::AIPatternBrain::Action action = brain.advanceFrame( kBrainFar ); // 들어선 프레임
    SW_EXPECT_EQUAL( kPatrol, brain.getStateID() );
    SW_EXPECT_EQUAL( 0, AIPatternBrainTestUtil::getStateFrame( brain ) );
    SW_EXPECT_TRUE( action._bStateChanged == SW_TRUE );
    SW_EXPECT_NEAR( 1.0f, action._moveX, kBrainTolerance );

    action = brain.advanceFrame( kBrainFar );
    SW_EXPECT_TRUE( action._bStateChanged == SW_FALSE );
    SW_EXPECT_EQUAL( 1, AIPatternBrainTestUtil::getStateFrame( brain ) );
    action = brain.advanceFrame( kBrainFar );
    SW_EXPECT_EQUAL( 2, AIPatternBrainTestUtil::getStateFrame( brain ) );
    SW_EXPECT_EQUAL( kPatrol, brain.getStateID() );

    action = brain.advanceFrame( kBrainFar ); // 사격에 들어선 프레임
    SW_EXPECT_EQUAL( kShoot, brain.getStateID() );
    SW_EXPECT_TRUE( action._bStateChanged == SW_TRUE );
    SW_EXPECT_TRUE( action._bFire == SW_TRUE );
    SW_EXPECT_TRUE( action._bAttack == SW_TRUE );
    SW_EXPECT_NEAR( 9.0f, action._fireSpeed, kBrainTolerance );
    SW_EXPECT_NEAR( 0.0f, action._moveX, kBrainTolerance );

    action = brain.advanceFrame( kBrainFar ); // frames=1 이라 바로 돌아간다
    SW_EXPECT_EQUAL( kPatrol, brain.getStateID() );
    SW_EXPECT_TRUE( action._bFire == SW_FALSE );
    SW_EXPECT_TRUE( action._bAttack == SW_FALSE );
}

/**
 * @brief [AIPatternBrainTest] 가까움은 거리가 정확히 범위와 같을 때 켜지고 시간보다 먼저 보며, 들어선 프레임에는 가까워도 넘어가지 않는다
 */
SW_TEST_CASE( AIPatternBrainTest, NearRangeIsInclusiveAndBeatsTime )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain brain{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( brain.initialize( *catalog._patternCatalog.find( sw::hashed_string( "gunner" ) ) ) );

    (void)brain.advanceFrame( 1.0f ); // 들어선 프레임
    SW_EXPECT_EQUAL( kPatrol, brain.getStateID() );
    (void)brain.advanceFrame( 5.01f );
    SW_EXPECT_EQUAL( kPatrol, brain.getStateID() );
    (void)brain.advanceFrame( kBrainFar );
    SW_EXPECT_EQUAL( 2, AIPatternBrainTestUtil::getStateFrame( brain ) );
    const sw::AIPatternBrain::Action action = brain.advanceFrame( 5.0f ); // 시간도 다 된 프레임 — 가까움이 이긴다
    SW_EXPECT_EQUAL( kAim, brain.getStateID() );
    SW_EXPECT_TRUE( action._bStateChanged == SW_TRUE );
}

/**
 * @brief [AIPatternBrainTest] 자기 자신으로 가는 가까움은 다시 들어서지 않고 시간만 다시 세고, 멀어지면 그때부터 센다. 다음 상태가 없으면 시간이 다 돼도 머문다
 */
SW_TEST_CASE( AIPatternBrainTest, SelfTransitionRestartsTheClockOnly )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain brain{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( brain.initialize( *catalog._patternCatalog.find( sw::hashed_string( "guard" ) ) ) );
    (void)brain.advanceFrame( kBrainFar );
    for ( int32 frame = 0; frame < 5; ++frame )
    {
        const sw::AIPatternBrain::Action action = brain.advanceFrame( 1.0f );
        SW_EXPECT_EQUAL( kWatch, brain.getStateID() );
        SW_EXPECT_EQUAL( 0, AIPatternBrainTestUtil::getStateFrame( brain ) );
        SW_EXPECT_TRUE( action._bStateChanged == SW_FALSE );
    }
    (void)brain.advanceFrame( kBrainFar );
    SW_EXPECT_EQUAL( 1, AIPatternBrainTestUtil::getStateFrame( brain ) );
    (void)brain.advanceFrame( kBrainFar );
    SW_EXPECT_EQUAL( kRest, brain.getStateID() );
    for ( int32 frame = 0; frame < 5; ++frame )
    {
        (void)brain.advanceFrame( 0.0f );
        SW_EXPECT_EQUAL( kRest, brain.getStateID() );
    }
    SW_EXPECT_EQUAL( 5, AIPatternBrainTestUtil::getStateFrame( brain ) ); // 다음 상태가 없어도 머무는 동안 프레임을 센다
}

/**
 * @brief [AIPatternBrainTest] 맞으면 `onHit` 이 있는 상태에서만 바로 경직으로 들어서고, 다음 프레임은 그 들어선 프레임이다
 */
SW_TEST_CASE( AIPatternBrainTest, HitGoesToStaggerOnlyWhenTheStateHasOne )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain brain{ catalog._patternCatalog };
    SW_EXPECT_FALSE( brain.notifyHit() ); // 패턴 없음
    SW_REQUIRE_TRUE( brain.initialize( *catalog._patternCatalog.find( sw::hashed_string( "gunner" ) ) ) );
    (void)brain.advanceFrame( kBrainFar );

    SW_EXPECT_TRUE( brain.notifyHit() );
    SW_EXPECT_EQUAL( kStagger, brain.getStateID() );
    SW_EXPECT_EQUAL( 0, AIPatternBrainTestUtil::getStateFrame( brain ) );
    const sw::AIPatternBrain::Action action = brain.advanceFrame( 0.0f );
    SW_EXPECT_TRUE( action._bStateChanged == SW_TRUE );
    SW_EXPECT_FALSE( brain.notifyHit() ); // 경직에는 onHit 이 없다
    SW_EXPECT_EQUAL( kStagger, brain.getStateID() );
}

/**
 * @brief [AIPatternBrainTest] 바라보는 쪽은 부호만 받아 이동에 곱한다(0 은 오른쪽)
 */
SW_TEST_CASE( AIPatternBrainTest, FacingKeepsOnlyTheSign )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain brain{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( brain.initialize( *catalog._patternCatalog.find( sw::hashed_string( "gunner" ) ), -7 ) );
    SW_EXPECT_EQUAL( -1, brain.getFacing() );
    SW_EXPECT_NEAR( -1.0f, brain.advanceFrame( kBrainFar )._moveX, kBrainTolerance );
    brain.setFacing( 0 );
    SW_EXPECT_EQUAL( 1, brain.getFacing() );
    SW_EXPECT_NEAR( 1.0f, brain.advanceFrame( kBrainFar )._moveX, kBrainTolerance );
}

/**
 * @brief [AIPatternBrainTest] 결함: 시작 상태가 목록에 없으면 첫 상태로 대신 시작했다. 패턴 없음 · 빈 상태 목록과 함께 거절하고, 앞 패턴의 진행도 남기지 않으며, 그 뒤 호출은 아무 일도 하지 않는다
 */
SW_TEST_CASE( AIPatternBrainTest, InitializeRejectsMissingStartWithoutFallback )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain brain{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( brain.initialize( *catalog._patternCatalog.find( sw::hashed_string( "gunner" ) ) ) );
    (void)brain.advanceFrame( kBrainFar );
    (void)brain.advanceFrame( kBrainFar );

    sw::AIPatternDef wrongStart;
    wrongStart._id    = sw::hashed_string( "wrong" );
    wrongStart._start = sw::hashed_string( "ghost" );
    sw::AIPatternStateDef state;
    state._id = sw::hashed_string( "only" );
    wrongStart._listState.push_back( state );

    SW_EXPECT_FALSE( brain.initialize( wrongStart ) );
    SW_EXPECT_TRUE( brain.getStateID().empty() );
    SW_EXPECT_EQUAL( 0, AIPatternBrainTestUtil::getStateFrame( brain ) );

    sw::AIPatternDef noState;
    noState._start = sw::hashed_string( "only" );
    SW_EXPECT_FALSE( brain.initialize( noState ) );

    const sw::AIPatternBrain::Action action = brain.advanceFrame( 0.0f );
    SW_EXPECT_TRUE( action._bFire == SW_FALSE );
    SW_EXPECT_TRUE( action._bStateChanged == SW_FALSE );
    SW_EXPECT_NEAR( 0.0f, action._moveX, kBrainTolerance );
    SW_EXPECT_FALSE( brain.notifyHit() );
}

/**
 * @brief [AIPatternBrainTest] 들어선 프레임 표시까지 왕복해, 읽은 두뇌가 원본과 같은 행동을 낸다(한 번만 쏘기를 다시 하거나 건너뛰지 않는다)
 */
SW_TEST_CASE( AIPatternBrainTest, StateRoundTripResumesIdentically )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain original{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( original.initialize( *catalog._patternCatalog.find( sw::hashed_string( "gunner" ) ), -1 ) );
    (void)original.advanceFrame( kBrainFar );
    SW_REQUIRE_TRUE( original.notifyHit() ); // 들어선 프레임이 남은 상태로 쓴다

    sw::Archive written;
    original.writeState( written );

    static_assert( std::is_default_constructible_v<sw::AIPatternBrain> == false, "AIPatternBrain 은 카탈로그와 함께만 만든다" );
    sw::AIPatternBrain restored{ catalog._patternCatalog };
    sw::Archive        reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( kStagger, restored.getStateID() );
    SW_EXPECT_EQUAL( -1, restored.getFacing() );

    for ( int32 frame = 0; frame < 10; ++frame )
    {
        const sw::AIPatternBrain::Action expected = original.advanceFrame( kBrainFar );
        const sw::AIPatternBrain::Action actual   = restored.advanceFrame( kBrainFar );
        SW_EXPECT_EQUAL( original.getStateID(), restored.getStateID() );
        SW_EXPECT_EQUAL( AIPatternBrainTestUtil::getStateFrame( original ), AIPatternBrainTestUtil::getStateFrame( restored ) );
        SW_EXPECT_EQUAL( expected._bFire, actual._bFire );
        SW_EXPECT_EQUAL( expected._bStateChanged, actual._bStateChanged );
    }
}

/**
 * @brief [AIPatternBrainTest] 모르는 패턴 · 상태, 범위 밖 프레임 · 바라보는 쪽 · 표시, 잘린 바이트를 거절하고 지금 상태를 그대로 둔다
 */
SW_TEST_CASE( AIPatternBrainTest, ReadRejectsBadBytesAndKeepsState )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain target{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( target.initialize( *catalog._patternCatalog.find( sw::hashed_string( "gunner" ) ) ) );

    const sw::hashed_string gunner{ "gunner" };
    const sw::hashed_string ghost{ "ghost" };
    const auto              expectRejected = [&target]( const sw::hashed_string& patternID, const sw::hashed_string& stateID, int32 frame, int32 facing, uint8 bEntered )
    {
        sw::Archive written;
        AIPatternBrainTestUtil::writeBrainBytes( written, target, patternID, stateID, frame, facing, bEntered );
        sw::Archive reading( written.getData(), written.getSize() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_EQUAL( kPatrol, target.getStateID() );
        SW_EXPECT_EQUAL( 1, target.getFacing() );
    };
    expectRejected( ghost, kPatrol, 0, 1, SW_FALSE );
    expectRejected( gunner, ghost, 0, 1, SW_FALSE );
    expectRejected( sw::hashed_string{}, kPatrol, 0, 1, SW_FALSE ); // 패턴 없이 상태만 있다
    expectRejected( gunner, kPatrol, -1, 1, SW_FALSE );
    expectRejected( gunner, kPatrol, 0, 0, SW_FALSE );
    expectRejected( gunner, kPatrol, 0, 2, SW_FALSE );
    expectRejected( gunner, kPatrol, 0, 1, 2 );

    sw::Archive written;
    AIPatternBrainTestUtil::writeBrainBytes( written, target, gunner, kAim, 0, -1, SW_FALSE );
    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target.readState( truncated ) );
    SW_EXPECT_EQUAL( kPatrol, target.getStateID() );

    sw::Archive whole( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( target.readState( whole ) );
    SW_EXPECT_EQUAL( kAim, target.getStateID() );
}

/** @brief [AIPatternBrainTest] 체력 비율이 단계 문턱 아래로 내려가면 그 단계의 시작 상태로 가고, 같은 단계로는 다시 가지 않는다 */
SW_TEST_CASE( AIPatternBrainTest, BossPhasesSwitchStateOncePerThreshold )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AIPatternTest>
  <Pattern id="boss" start="walk"><State id="walk"/><State id="rage"/><State id="last"/><Phase below="0.6" start="rage"/><Phase below="0.3" start="last"/></Pattern>
</AIPatternTest>)",
                                                   "AIPatternBrainTest" ) );
    sw::AIPatternBrain brain{ catalog._patternCatalog };
    SW_REQUIRE_TRUE( brain.initialize( *catalog._patternCatalog.find( sw::hashed_string( "boss" ) ) ) );
    SW_EXPECT_FALSE( brain.enterPhase( 0.8f ) );
    SW_EXPECT_TRUE( brain.enterPhase( 0.5f ) );
    SW_EXPECT_TRUE( brain.getStateID() == sw::hashed_string( "rage" ) );
    SW_EXPECT_FALSE( brain.enterPhase( 0.4f ) );
    SW_EXPECT_TRUE( brain.enterPhase( 0.1f ) );
    SW_EXPECT_TRUE( brain.getStateID() == sw::hashed_string( "last" ) );
    SW_EXPECT_EQUAL( 2, brain.getPhaseCount() );
}

/** @brief [AIPatternBrainTest] 다가가는 걸음은 플레이어를 지나치지 않고 x 가 같으면 0 이며, 물러나는 걸음은 자르지 않는다 */
SW_TEST_CASE( AIPatternBrainTest, WalkDeltaStopsAtThePlayer )
{
    AIPatternTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBrainXML, "AIPatternBrainTest" ) );
    sw::AIPatternBrain  brain{ catalog._patternCatalog };
    sw::AIPatternBrain::Action approach;
    approach._moveX = 1.0f;
    sw::AIPatternBrain::Action backOff;
    backOff._moveX = -1.0f;
    SW_EXPECT_NEAR( 0.5f, brain.computeWalkDelta( approach, 0.5f, 2.0f ), kBrainTolerance );
    SW_EXPECT_NEAR( 0.2f, brain.computeWalkDelta( approach, 0.5f, 0.2f ), kBrainTolerance );
    SW_EXPECT_NEAR( 0.0f, brain.computeWalkDelta( approach, 0.5f, 0.0f ), kBrainTolerance );
    SW_EXPECT_NEAR( -0.5f, brain.computeWalkDelta( backOff, 0.5f, 0.0f ), kBrainTolerance );
    brain.setFacing( -1 );
    SW_EXPECT_NEAR( -0.2f, brain.computeWalkDelta( backOff, 0.5f, -0.2f ), kBrainTolerance ); // 왼쪽을 보면 음수가 다가가는 쪽이다
}

/** @brief [AIPatternBrainTest] 상태가 없는 패턴, 겹친 상태 id, 문턱이 내려가지 않는 단계, 자기 자신으로 이어지는 공격 상태는 까닭을 남기고 읽기가 실패한다 */
SW_TEST_CASE( AIPatternBrainTest, ReadXMLRejectsBrokenPatterns )
{
    SW_EXPECT_LOG( "AIPatternDef.NoState" );
    SW_EXPECT_LOG( "AIPatternDef.DuplicateState" );
    SW_EXPECT_LOG( "AIPatternDef.PhaseOrder" );
    SW_EXPECT_LOG( "AIPatternDef.AttackRepeatsSelf" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" ); // 상태가 없는 패턴의 start 는 가리킬 것도 없다
    AIPatternTestCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AIPatternTest>
  <Pattern id="noState" start="a"/>
  <Pattern id="twoStates" start="a"><State id="a"/><State id="a"/></Pattern>
  <Pattern id="phaseOrder" start="a"><State id="a"/><Phase below="0.3" start="a"/><Phase below="0.6" start="a"/></Pattern>
  <Pattern id="attackLoop" start="a"><State id="a" attack="true" next="a"/></Pattern>
</AIPatternTest>)",
                                                   "AIPatternBrainTest" ) );
}

SW_TEST_FILE_END()
