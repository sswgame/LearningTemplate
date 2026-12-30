// AdventureRelicStateTest — 유물 능력(자석 · 정지 · 되돌리기 · 폭탄 · 조립 · 베끼기 · 곡 · 가면)과 발판 퍼즐 · 시간 순환의 규칙(nogpu, 에셋 없음).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestAdventureRelicState )

using namespace sw;

namespace
{
    struct RelicFixture
    {
        static constexpr float32 kStep = 1.0f / 60.0f;

        AdventureRegionCatalog _regions;
        AdventureRelicRules    _rules;
        AdventureRelicState    _relicState;
        float2                 _position{ 0.0f, 0.0f };
        float2                 _forward{ 1.0f, 0.0f };
        AdventureRelicState::LiftInput _lift{};
        bool                   _bMetalGear{ false };
        int32                  _struckPlayerCount{ 0 };
        int32                  _struckGroundCount{ 0 };

        bool open()
        {
            static constexpr const utf8* kRegions = "<AdventureRegionCatalog><Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                    "<Prop id=\"crate\" at=\"2,0\" type=\"Metal\"/><Prop id=\"rock\" at=\"2,-2\" type=\"Rock\"/>"
                                                    "<Prop id=\"left\" at=\"-4,-2\" type=\"Wood\"/><Prop id=\"right\" at=\"-4,-3\" type=\"Wood\"/>"
                                                    "<Plate id=\"plate\" at=\"-3,0\" radius=\"1\" flag=\"adventureRelicTest.plate\"/>"
                                                    "</Region></AdventureRegionCatalog>";
            test::TestRunner::declareTestFlags( { "adventureRelicTest.visited", "adventureRelicTest.plate" } );
            if ( _regions.loadFromDetachedText( kRegions, "AdventureRelicStateTest" ) == false )
                return false;
            _relicState.reset( _regions, _rules );
            return true;
        }

        void select( AdventurePower power )
        {
            while ( _relicState.getPower() != power )
            {
                _relicState.cyclePower();
            }
        }

        AdventureRelicState::UseResult use() { return _relicState.usePower( _rules, _position, _forward ); }

        /** @brief 곡을 차례로 연주해 폭풍을 부릅니다(해질녘 · 새벽 · 폭풍). */
        void callStorm()
        {
            select( AdventurePower::Song );
            for ( int32 index = 0; index < 3; ++index )
            {
                (void)use();
            }
        }

        void run( float32 seconds )
        {
            for ( float32 elapsed = 0.0f; elapsed < seconds; elapsed += kStep )
            {
                const AdventureRelicState::StepResult tick = _relicState.update( _rules, _regions, _position, _forward, kStep, _bMetalGear );
                _struckPlayerCount += tick._bStruckPlayer ? 1 : 0;
                _struckGroundCount += tick._bStruckGround ? 1 : 0;
                _relicState.updateAltitude( _rules, _position, _lift, kStep );
            }
        }

        float32 getX( const utf8* pID ) const
        {
            const AdventurePropState* const pProp = _relicState.findProp( hashed_string( pID ) );
            return pProp != nullptr ? pProp->_position._x : 0.0f;
        }
    };
} // namespace

/** @brief [AdventureRelicStateTest] 자석으로 옮겨 내려놓은 금속만 발판을 누른다 */
SW_TEST_CASE( AdventureRelicStateTest, MagnetCarriesMetalOntoThePlate )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    const AdventurePuzzleDef& plate = fixture._regions.getAll().front()._listPlate.front();
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Grabbed );
    fixture._position = float2{ -1.5f, 0.0f };
    fixture._forward  = float2{ -1.0f, 0.0f };
    fixture.run( 0.2f );
    SW_EXPECT_NEAR( -3.0f, fixture.getX( "crate" ), 0.01f );
    SW_EXPECT_FALSE( fixture._relicState.isPlateWeighed( plate, fixture._position ) );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Dropped );
    SW_EXPECT_TRUE( fixture._relicState.isPlateWeighed( plate, fixture._position ) );
}

/** @brief [AdventureRelicStateTest] 멈춘 물체는 때린 만큼 모았다가 풀리며 날아가고, 되돌리면 처음 자리로 온다 */
SW_TEST_CASE( AdventureRelicStateTest, StasisLaunchesThenRecallRewinds )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture.select( AdventurePower::Stasis );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Froze );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Struck );
    fixture.run( 1.0f );
    SW_EXPECT_NEAR( 2.0f, fixture.getX( "crate" ), 0.01f );
    fixture.run( 6.0f );
    SW_EXPECT_TRUE( fixture.getX( "crate" ) > 3.0f );
    fixture._position = float2{ 1.0f, 0.0f };
    fixture.select( AdventurePower::Recall );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Recalling );
    fixture.run( 4.0f );
    SW_EXPECT_NEAR( 2.0f, fixture.getX( "crate" ), 0.01f );
}

/** @brief [AdventureRelicStateTest] 폭탄은 반경 안의 바위를 부수고, 부순 자리는 더 막지 않는다 */
SW_TEST_CASE( AdventureRelicStateTest, BombBreaksRock )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    SW_EXPECT_TRUE( fixture._relicState.isBlocked( float2{ 2.0f, 0.0f }, float2{ 2.0f, -2.0f } ) );
    fixture.select( AdventurePower::Bomb );
    fixture._position = float2{ 2.0f, -1.0f };
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::BombPlaced );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::BombBurst );
    SW_EXPECT_EQUAL( 1, fixture._relicState.getBrokenCount() );
    SW_EXPECT_TRUE( fixture._relicState.findProp( hashed_string( "rock" ) ) == nullptr );
    SW_EXPECT_FALSE( fixture._relicState.isBlocked( float2{ 2.0f, 0.0f }, float2{ 2.0f, -2.0f } ) );
}

/** @brief [AdventureRelicStateTest] 두 판자를 붙이면 장치가 되어 타고 빨라진다. 베낀 물체는 상한까지만 불러낸다 */
SW_TEST_CASE( AdventureRelicStateTest, AttachedDeviceCarriesAndCopyIsCapped )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture._position = float2{ -3.0f, -2.5f };
    fixture.select( AdventurePower::Attach );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Attached );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Boarded );
    SW_EXPECT_TRUE( fixture._relicState.computeSpeedScale( fixture._rules ) > 1.0f );
    fixture.select( AdventurePower::Copy );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Remembered );
    for ( int32 count = 0; count < fixture._rules._maxCopyCount; ++count )
    {
        SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Summoned );
    }
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::CopyLimit );
}

/** @brief [AdventureRelicStateTest] 타고 있는 장치를 무기에 합치면 내리고, 붙어 있던 것은 떨어진다 */
SW_TEST_CASE( AdventureRelicStateTest, FusingTheRiddenDeviceEndsTheRide )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture._position = float2{ -3.0f, -2.5f };
    fixture.select( AdventurePower::Attach );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Attached );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Boarded );
    fixture.run( 0.1f );
    fixture.select( AdventurePower::Fuse );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Fused );
    SW_EXPECT_FALSE( fixture._relicState.isRiding() );
    SW_EXPECT_NEAR( 1.0f, fixture._relicState.computeSpeedScale( fixture._rules ), 0.001f );
    for ( const AdventurePropState& prop : fixture._relicState.getProps() )
    {
        SW_EXPECT_TRUE( prop._root.empty() );
    }
}

/** @brief [AdventureRelicStateTest] 합친 재료가 무기 피해를 더하고, 얼음 기둥은 셋을 넘지 않는다 */
SW_TEST_CASE( AdventureRelicStateTest, FuseAddsDamageAndPillarsAreCapped )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    SW_EXPECT_EQUAL( 0, fixture._relicState.computeFuseBonus( fixture._rules ) );
    fixture.select( AdventurePower::Fuse );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Fused );
    SW_EXPECT_EQUAL( fixture._rules._metalFuseBonus, fixture._relicState.computeFuseBonus( fixture._rules ) );
    for ( int32 index = 0; index < 5; ++index )
    {
        fixture._relicState.raisePillar( float2{ static_cast<float32>( index ), 4.0f } );
    }
    SW_EXPECT_EQUAL( 3, fixture._relicState.countPillar() );
}

/** @brief [AdventureRelicStateTest] 녹은 기둥은 목록에 남지 않아, 아무리 세워도 판 상태가 커지지 않는다 */
SW_TEST_CASE( AdventureRelicStateTest, MeltedPillarsLeaveTheList )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    const size_t placedCount = fixture._relicState.getProps().size();
    for ( int32 index = 0; index < 200; ++index )
    {
        fixture._relicState.raisePillar( float2{ 5.0f, 4.0f } );
    }
    SW_EXPECT_EQUAL( 3, fixture._relicState.countPillar() );
    SW_EXPECT_EQUAL( placedCount + 3, fixture._relicState.getProps().size() );
}

/** @brief [AdventureRelicStateTest] 바위에 매달려 오르면 윗면에 서고, 벗어나면 땅으로 떨어진다 */
SW_TEST_CASE( AdventureRelicStateTest, ClimbingEndsOnTopOfTheRock )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    const float2 rock{ 2.0f, -2.0f };
    fixture._position        = float2{ 2.0f, -1.3f };
    fixture._lift._bClimbing = true;
    SW_EXPECT_TRUE( fixture._relicState.isBlocked( fixture._position, rock ) );
    fixture.run( 1.0f );
    SW_EXPECT_FALSE( fixture._relicState.isBlocked( fixture._position, rock ) );
    const float32 topHeight = fixture._relicState.getAltitude();
    fixture._position         = rock;
    fixture._lift._bClimbing  = false;
    fixture.run( 0.5f );
    SW_EXPECT_NEAR( topHeight, fixture._relicState.getAltitude(), 0.001f );
    fixture._position = float2{ 2.0f, 0.0f };
    fixture.run( 0.5f );
    SW_EXPECT_NEAR( 0.0f, fixture._relicState.getAltitude(), 0.001f );
}

/** @brief [AdventureRelicStateTest] 상승 기류는 몸을 띄우고, 벗어나면 활공해 천천히 내려오고, 지구력이 다하면 바로 떨어진다 */
SW_TEST_CASE( AdventureRelicStateTest, UpdraftLiftsThenGlidesDown )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture._lift._bUpdraft = true;
    fixture.run( 2.0f );
    SW_EXPECT_NEAR( fixture._rules._updraftHeight, fixture._relicState.getAltitude(), 0.001f );
    SW_EXPECT_TRUE( fixture._relicState.isGliding() );
    fixture._lift._bUpdraft = false;
    fixture.run( 1.0f );
    SW_EXPECT_NEAR( fixture._rules._updraftHeight - fixture._rules._glideFallSpeed, fixture._relicState.getAltitude(), 0.05f );
    SW_EXPECT_TRUE( fixture._relicState.isGliding() );
    fixture._lift._bCanGlide = false;
    fixture.run( 0.5f );
    SW_EXPECT_FALSE( fixture._relicState.isGliding() );
    SW_EXPECT_NEAR( 0.0f, fixture._relicState.getAltitude(), 0.001f );
    // 지구력이 없으면 기류 위에 서도 뜨지 않는다.
    fixture._lift._bUpdraft = true;
    fixture.run( 0.5f );
    SW_EXPECT_NEAR( 0.0f, fixture._relicState.getAltitude(), 0.001f );
}

/** @brief [AdventureRelicStateTest] 걸음의 지구력 행동은 매달리기 · 활공 · 헤엄 · 질주 차례로 고르고, 떠 있는 동안은 헤엄 · 질주가 아니다 */
SW_TEST_CASE( AdventureRelicStateTest, StaminaActionFollowsTheBody )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    AdventureRelicState::BodyInput input;
    SW_EXPECT_TRUE( fixture._relicState.chooseStaminaAction( input ) == &AdventureStaminaActions::_idle );
    input._bSprint = true;
    SW_EXPECT_TRUE( fixture._relicState.chooseStaminaAction( input ) == &AdventureStaminaActions::_sprint );
    input._bInWater = true;
    SW_EXPECT_TRUE( fixture._relicState.chooseStaminaAction( input ) == &AdventureStaminaActions::_swim );
    fixture._lift._bUpdraft = true;
    fixture.run( 0.2f );
    SW_EXPECT_TRUE( fixture._relicState.chooseStaminaAction( input ) == &AdventureStaminaActions::_glide );
    input._bClimbing = true;
    SW_EXPECT_TRUE( fixture._relicState.chooseStaminaAction( input ) == &AdventureStaminaActions::_climb );
    fixture._relicState.land();
    input._bClimbing = false;
    SW_EXPECT_TRUE( fixture._relicState.chooseStaminaAction( input ) == &AdventureStaminaActions::_swim );
}

/** @brief [AdventureRelicStateTest] 정해진 날수가 지나면 물체가 처음 자리로 돌아간다 */
SW_TEST_CASE( AdventureRelicStateTest, DaysRunOutAndTheWorldReturns )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture._rules._dayLength    = Duration::fromSeconds( 1 );
    fixture._rules._loopDayCount = 2;
    SW_EXPECT_EQUAL( 6 * 60, fixture._relicState.computeScheduleMinute( fixture._rules ) );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Grabbed );
    fixture._position = float2{ -5.0f, 0.0f };
    fixture.run( 1.5f );
    SW_EXPECT_EQUAL( 1, fixture._relicState.getDay() );
    fixture.run( 1.0f );
    SW_EXPECT_EQUAL( 1, fixture._relicState.getLoopCount() );
    SW_EXPECT_NEAR( 2.0f, fixture.getX( "crate" ), 0.01f );
}

/** @brief [AdventureRelicStateTest] 금속 장비를 지니면 불꽃이 튄 뒤 벼락이 치고, 넣으면 놓인 금속을 친다 */
SW_TEST_CASE( AdventureRelicStateTest, LightningStrikesCarriedMetalUnlessStowed )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture._bMetalGear = true;
    fixture.callStorm();
    fixture.run( 3.0f );
    SW_EXPECT_TRUE( fixture._relicState.isSparking() );
    SW_EXPECT_EQUAL( 0, fixture._struckPlayerCount );
    fixture.run( 1.5f );
    SW_EXPECT_EQUAL( 1, fixture._struckPlayerCount );
    fixture._relicState.toggleStow();
    fixture.run( 4.0f );
    SW_EXPECT_FALSE( fixture._relicState.isSparking() );
    SW_EXPECT_EQUAL( 1, fixture._struckPlayerCount );
    SW_EXPECT_EQUAL( 1, fixture._struckGroundCount );
}

/** @brief [AdventureRelicStateTest] 달리기는 시간 안에 끝에 닿아야 풀린다 */
SW_TEST_CASE( AdventureRelicStateTest, RaceNeedsTheEndInTime )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    AdventurePuzzleDef race;
    race._id        = hashed_string( "race" );
    race._end       = float2{ 6.0f, 0.0f };
    race._timeLimit = Duration::fromSeconds( 2 );
    SW_EXPECT_FALSE( fixture._relicState.updateRace( race, float2{ 6.0f, 0.0f } ) );
    SW_EXPECT_FALSE( fixture._relicState.updateRace( race, race._position ) );
    fixture.run( 1.0f );
    SW_EXPECT_TRUE( fixture._relicState.updateRace( race, race._end ) );
    fixture.run( 1.5f );
    SW_EXPECT_FALSE( fixture._relicState.updateRace( race, race._end ) );
}

/** @brief [AdventureRelicStateTest] 타고 있는 바위 장치와 이미 겹친 바위는 걸음을 막지 않고, 멈춘 금속은 자석에 들리지 않는다 */
SW_TEST_CASE( AdventureRelicStateTest, RidingOrOverlappingRockDoesNotTrapThePlayer )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    const float2 rock{ 2.0f, -2.0f };
    SW_EXPECT_FALSE( fixture._relicState.isBlocked( rock, float2{ 2.3f, -2.0f } ) );
    fixture._position = float2{ 2.0f, -1.0f };
    fixture.select( AdventurePower::Attach );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Attached );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Boarded );
    fixture.run( 0.1f );
    SW_EXPECT_FALSE( fixture._relicState.isBlocked( float2{ 3.0f, -1.0f }, fixture._position ) );
    fixture._relicState.reset( fixture._regions, fixture._rules );
    fixture._position = float2{ 0.0f, 0.0f };
    fixture.select( AdventurePower::Stasis );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Froze );
    fixture.select( AdventurePower::Magnet );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::NothingInReach );
}

/** @brief [AdventureRelicStateTest] 날린 물체는 지역 밖으로 나가지 않는다 */
SW_TEST_CASE( AdventureRelicStateTest, LaunchedPropStaysInsideTheRegion )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture.select( AdventurePower::Stasis );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Froze );
    for ( int32 index = 0; index < 40; ++index )
    {
        SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Struck );
    }
    fixture.run( 8.0f );
    SW_EXPECT_TRUE( fixture._regions.findAt( fixture._relicState.findProp( hashed_string( "crate" ) )->_position ) != nullptr );
}

/** @brief [AdventureRelicStateTest] 방패 타기는 잠깐 빨라지고, 횟수를 다 쓰면 방패가 닳아 못 탄다 */
SW_TEST_CASE( AdventureRelicStateTest, ShieldSurfSpeedsUpThenWears )
{
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture.open() );
    fixture.select( AdventurePower::ShieldSurf );
    for ( int32 index = 0; index < fixture._rules._surfCharges; ++index )
    {
        SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Surfing );
        SW_EXPECT_TRUE( fixture._relicState.computeSpeedScale( fixture._rules ) > 1.0f );
        fixture.run( 4.0f );
        SW_EXPECT_NEAR( 1.0f, fixture._relicState.computeSpeedScale( fixture._rules ), 0.001f );
    }
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::ShieldWorn );
}

/** @brief [AdventureRelicStateTest] 천장 뚫기는 시간을 두고 오르내리고, 천장에서 멀어지면 떨어진다 */
SW_TEST_CASE( AdventureRelicStateTest, AscendMovesUpOverTimeAndDropsOutsideTheCeiling )
{
    test::TestRunner::declareTestFlags( { "adventureRelicTest.visited" } );
    RelicFixture fixture;
    SW_REQUIRE_TRUE( fixture._regions.loadFromDetachedText( "<AdventureRegionCatalog><Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                          "<Prop id=\"arch\" at=\"0,0\" type=\"Ceiling\"/></Region></AdventureRegionCatalog>",
                                                          "AdventureRelicStateTest" ) );
    fixture._relicState.reset( fixture._regions, fixture._rules );
    fixture.select( AdventurePower::Ascend );
    SW_EXPECT_TRUE( fixture.use()._result == AdventureRelicResult::Ascended );
    fixture.run( RelicFixture::kStep );
    SW_EXPECT_FALSE( fixture._relicState.isHigh() );
    SW_EXPECT_TRUE( fixture._relicState.getAltitude() > 0.0f );
    fixture.run( 0.5f );
    SW_EXPECT_TRUE( fixture._relicState.isHigh() );
    SW_EXPECT_NEAR( fixture._rules._ascendHeight, fixture._relicState.getAltitude(), 0.001f );
    fixture._position = float2{ fixture._rules._reach + 1.0f, 0.0f };
    fixture.run( 0.5f );
    SW_EXPECT_FALSE( fixture._relicState.isHigh() );
    SW_EXPECT_NEAR( 0.0f, fixture._relicState.getAltitude(), 0.001f );
}

/** @brief [AdventureRelicStateTest] 막힌 길은 열리기 전에 들어서는 걸음만 막고, 도구 없는 막힌 길 줄은 거절한다 */
SW_TEST_CASE( AdventureRelicStateTest, BarrierBlocksEnteringUntilItsFlagIsSet )
{
    test::TestRunner::declareTestFlags( { "adventureRelicTest.visited", "adventureRelicTest.opened", "adventureRelicTest.tool" } );
    AdventureRegionCatalog regions;
    SW_REQUIRE_TRUE( regions.loadFromDetachedText( "<AdventureRegionCatalog><Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                   "<Barrier id=\"b\" min=\"-10,-6\" max=\"10,-5\" flag=\"adventureRelicTest.opened\" needs=\"adventureRelicTest.tool\"/>"
                                                   "</Region></AdventureRegionCatalog>",
                                                   "AdventureRelicStateTest" ) );
    GameFlags    flags;
    const float2 outside{ 0.0f, -4.9f };
    const float2 inside{ 0.0f, -5.1f };
    const AdventureBarrierDef* const pBarrier = regions.findClosedBarrier( outside, inside, flags );
    SW_REQUIRE_TRUE( pBarrier != nullptr );
    SW_EXPECT_TRUE( regions.findClosedBarrier( inside, outside, flags ) == nullptr );
    flags.setFlag( pBarrier->_flag );
    SW_EXPECT_TRUE( regions.findClosedBarrier( outside, inside, flags ) == nullptr );

    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "Adventure.RegionSkipped" );
    AdventureRegionCatalog broken;
    SW_EXPECT_FALSE( broken.loadFromDetachedText( "<AdventureRegionCatalog><Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                  "<Barrier id=\"b\" min=\"0,0\" max=\"1,1\" flag=\"adventureRelicTest.opened\"/></Region></AdventureRegionCatalog>",
                                                  "AdventureRelicStateTest" ) );
}

/** @brief [AdventureRelicStateTest] 지역 안에서 겹친 id 와 지역끼리 겹친 `<Prop>` id 는 표를 거절한다 — 물체 상태는 id 로 찾는다 */
SW_TEST_CASE( AdventureRelicStateTest, RepeatedRowIDIsRejected )
{
    test::TestRunner::declareTestFlags( { "adventureRelicTest.visited", "adventureRelicTest.plate" } );
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SW_EXPECT_LOG( "Adventure.PropDefinedTwice" );
    SW_EXPECT_LOG( "Adventure.RegionSkipped" );
    AdventureRegionCatalog samePlate;
    SW_EXPECT_FALSE( samePlate.loadFromDetachedText( "<AdventureRegionCatalog><Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                     "<Plate id=\"plate\" at=\"0,0\" radius=\"1\" flag=\"adventureRelicTest.plate\"/>"
                                                     "<Plate id=\"plate\" at=\"2,0\" radius=\"1\" flag=\"adventureRelicTest.plate\"/></Region></AdventureRegionCatalog>",
                                                     "AdventureRelicStateTest" ) );
    AdventureRegionCatalog sameProp;
    SW_EXPECT_FALSE( sameProp.loadFromDetachedText( "<AdventureRegionCatalog>"
                                                    "<Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                    "<Prop id=\"crate\" at=\"0,0\" type=\"Metal\"/></Region>"
                                                    "<Region id=\"b\" min=\"20,-8\" max=\"40,8\" respawn=\"30,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                    "<Prop id=\"crate\" at=\"30,0\" type=\"Metal\"/></Region></AdventureRegionCatalog>",
                                                    "AdventureRelicStateTest" ) );
}

/** @brief [AdventureRelicStateTest] 지역의 `<Cell>` 을 읽고, 시간이 없는 달리기 발판은 표 전체를 거절한다 */
SW_TEST_CASE( AdventureRelicStateTest, RegionReadsCellsAndRefusesRaceWithoutTime )
{
    test::TestRunner::declareTestFlags( { "adventureRelicTest.visited", "adventureRelicTest.plate" } );
    AdventureRegionCatalog regions;
    SW_REQUIRE_TRUE( regions.loadFromDetachedText( "<AdventureRegionCatalog><Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                   "<Cell at=\"1.5,2.5\" material=\"Water\"/></Region></AdventureRegionCatalog>",
                                                   "AdventureRelicStateTest" ) );
    const AdventureRegionDef& region = regions.getAll().front();
    SW_REQUIRE_TRUE( region._listCell.size() == 1 );
    SW_EXPECT_TRUE( region._listCell.front()._material == AdventureMaterial::Water );
    SW_EXPECT_NEAR( 2.5f, region._listCell.front()._position._y, 0.001f );
    SW_EXPECT_LOG( "Adventure.RaceWithoutTime" );
    SW_EXPECT_LOG( "Adventure.RegionSkipped" );
    AdventureRegionCatalog broken;
    SW_EXPECT_FALSE( broken.loadFromDetachedText( "<AdventureRegionCatalog><Region id=\"a\" min=\"-10,-8\" max=\"10,8\" respawn=\"0,0\" visitedFlag=\"adventureRelicTest.visited\">"
                                                  "<Plate id=\"race\" at=\"0,0\" radius=\"1\" flag=\"adventureRelicTest.plate\" type=\"Race\" end=\"2,0\"/></Region></AdventureRegionCatalog>",
                                                  "AdventureRelicStateTest" ) );
}

SW_TEST_FILE_END()
