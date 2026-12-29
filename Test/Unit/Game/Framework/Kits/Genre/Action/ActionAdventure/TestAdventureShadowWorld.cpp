// AdventureShadowWorldTest — 빛 · 어둠 겹세계 규칙: 틈과 거울로 겹 넘기, 돌아갈 틈, 한쪽 겹에만 선 벽, 부적 없는 변한 모습, 등불 밖 어둠의 체력 깎기(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRelicState.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureShadowWorld.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

SW_TEST_FILE_BEGIN( TestAdventureShadowWorld )

using namespace sw;

namespace
{
    /** @brief 틈 (0, 0), 등불 (10, 0) 반지름 3, 빛 세계에만 선 벽 x 4..6, 어둠에만 선 벽 x -6..-4 인 규칙입니다. */
    AdventureShadowWorldRules makeRules()
    {
        AdventureShadowWorldRules rules;
        rules._listPortal.push_back( float2{ 0.0f, 0.0f } );
        rules._listLamp.push_back( float2{ 10.0f, 0.0f } );
        AdventureLayerWallDef lightWall;
        lightWall._id    = hashed_string( "light_gate" );
        lightWall._layer = AdventureWorldLayer::Light;
        lightWall._min   = float2{ 4.0f, -5.0f };
        lightWall._max   = float2{ 6.0f, 5.0f };
        AdventureLayerWallDef shadowWall = lightWall;
        shadowWall._id                   = hashed_string( "shadow_thorns" );
        shadowWall._layer                = AdventureWorldLayer::Shadow;
        shadowWall._min                  = float2{ -6.0f, -5.0f };
        shadowWall._max                  = float2{ -4.0f, 5.0f };
        rules._listWall.push_back( lightWall );
        rules._listWall.push_back( shadowWall );
        rules._portalRadius  = 1.5f;
        rules._lampRadius    = 3.0f;
        rules._drainQuarters = 1;
        rules._drainInterval = Duration::fromSeconds( 2 );
        return rules;
    }
} // namespace

/** @brief [AdventureShadowWorldTest] 빛 세계에서는 틈 곁에서만 어둠으로 가고, 어둠에서는 어디서나 돌아오며 그 자리에 돌아갈 틈이 남는다. 그 틈은 한 번 쓰면 사라진다 */
SW_TEST_CASE( AdventureShadowWorldTest, PortalLeadsInAndTheMirrorLeavesAWayBack )
{
    const AdventureShadowWorldRules rules = makeRules();
    AdventureShadowWorld            world;
    SW_EXPECT_TRUE( world.shift( rules, float2{ 3.0f, 0.0f }, true ) == AdventureWorldShift::NoPortal ); // 틈에서 멀다
    SW_EXPECT_FALSE( world.isShadow() );
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 1.0f, 0.0f }, true ) == AdventureWorldShift::Entered );
    SW_EXPECT_TRUE( world.isShadow() );
    SW_EXPECT_FALSE( world.isTransformed() );

    SW_REQUIRE_TRUE( world.shift( rules, float2{ 8.0f, 2.0f }, true ) == AdventureWorldShift::Returned ); // 거울은 어디서나
    SW_EXPECT_FALSE( world.isShadow() );
    SW_REQUIRE_TRUE( world.hasReturnPortal() );
    SW_EXPECT_NEAR( 8.0f, world.getReturnPortal()._x, 1.0e-5f );

    SW_REQUIRE_TRUE( world.shift( rules, float2{ 8.5f, 2.0f }, true ) == AdventureWorldShift::Entered ); // 돌아갈 틈으로
    SW_EXPECT_FALSE( world.hasReturnPortal() );                                                              // 한 번 쓰면 사라진다
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 12.0f, 0.0f }, true ) == AdventureWorldShift::Returned );
    SW_EXPECT_TRUE( world.shift( rules, float2{ 8.5f, 2.0f }, true ) == AdventureWorldShift::NoPortal ); // 새 틈은 (12, 0) 에 있다
}

/** @brief [AdventureShadowWorldTest] 한쪽 겹에만 선 벽은 그 겹에서만 막고, 넘어갈 겹의 그 자리가 벽 안이면 넘지 못한다 */
SW_TEST_CASE( AdventureShadowWorldTest, OneLayerWallsBlockOnlyTheirLayerAndRefuseTheShift )
{
    AdventureShadowWorldRules rules = makeRules();
    SW_EXPECT_TRUE( rules.isBlocked( AdventureWorldLayer::Light, float2{ 5.0f, 0.0f } ) );
    SW_EXPECT_FALSE( rules.isBlocked( AdventureWorldLayer::Shadow, float2{ 5.0f, 0.0f } ) ); // 어둠에서는 빛의 문을 지나간다
    SW_EXPECT_TRUE( rules.isBlocked( AdventureWorldLayer::Shadow, float2{ -5.0f, 0.0f } ) );
    SW_EXPECT_FALSE( rules.isBlocked( AdventureWorldLayer::Light, float2{ -5.0f, 0.0f } ) );

    AdventureShadowWorld world;
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 0.0f, 0.0f }, true ) == AdventureWorldShift::Entered );
    SW_EXPECT_TRUE( world.shift( rules, float2{ 5.0f, 0.0f }, true ) == AdventureWorldShift::Blocked ); // 빛 세계의 그 자리는 문 안이다 — 튕겨 돌아온다
    SW_EXPECT_TRUE( world.isShadow() );
    SW_EXPECT_FALSE( world.hasReturnPortal() );

    rules._listPortal.push_back( float2{ -5.0f, 0.0f } ); // 어둠의 가시 안으로 이어지는 틈
    AdventureShadowWorld other;
    SW_EXPECT_TRUE( other.shift( rules, float2{ -5.0f, 0.0f }, true ) == AdventureWorldShift::Blocked );
    SW_EXPECT_FALSE( other.isShadow() );
}

/** @brief [AdventureShadowWorldTest] 걸음은 밖에서 벽으로 들어갈 때만 막히고, 벽 안에서는 걸어 나온다. 다른 겹의 벽은 보지 않는다 */
SW_TEST_CASE( AdventureShadowWorldTest, MoveIsBlockedOnlyIntoAWallFromOutside )
{
    const AdventureShadowWorldRules rules = makeRules();
    const float2                    outside{ 3.5f, 0.0f };
    const float2                    inside{ 4.5f, 0.0f };
    SW_EXPECT_TRUE( rules.isMoveBlocked( AdventureWorldLayer::Light, outside, inside ) );
    SW_EXPECT_FALSE( rules.isMoveBlocked( AdventureWorldLayer::Light, inside, float2{ 4.2f, 0.0f } ) ); // 벽 데이터가 바뀐 옛 세이브 — 아직 안이어도 움직인다
    SW_EXPECT_FALSE( rules.isMoveBlocked( AdventureWorldLayer::Light, inside, outside ) );
    SW_EXPECT_FALSE( rules.isMoveBlocked( AdventureWorldLayer::Shadow, outside, inside ) );
}

/** @brief [AdventureShadowWorldTest] 부적 없이 어둠에 들어가면 변한 모습이 되고, 부적을 얻거나 빛 세계로 돌아오면 풀린다 */
SW_TEST_CASE( AdventureShadowWorldTest, EnteringWithoutTheCharmTransformsUntilTheCharmOrTheLight )
{
    AdventureShadowWorldRules rules = makeRules();
    rules._drainQuarters            = 0; // 모습만 본다
    AdventureShadowWorld world;
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 0.0f, 0.0f }, false ) == AdventureWorldShift::Entered );
    SW_EXPECT_TRUE( world.isTransformed() );
    SW_EXPECT_EQUAL( 0, world.update( rules, float2{ 0.0f, 0.0f }, 0.1f, false ) );
    SW_EXPECT_TRUE( world.isTransformed() );
    SW_EXPECT_EQUAL( 0, world.update( rules, float2{ 0.0f, 0.0f }, 0.1f, true ) ); // 어둠 안에서 부적을 얻었다
    SW_EXPECT_FALSE( world.isTransformed() );

    SW_REQUIRE_TRUE( world.shift( rules, float2{ 0.0f, 0.0f }, false ) == AdventureWorldShift::Returned );
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 0.0f, 0.0f }, false ) == AdventureWorldShift::Entered );
    SW_EXPECT_TRUE( world.isTransformed() );
    world.returnToLight(); // 쓰러져 빛 세계에서 일어선다
    SW_EXPECT_FALSE( world.isTransformed() );
    SW_EXPECT_FALSE( world.isShadow() );
}

/** @brief [AdventureShadowWorldTest] 어둠의 공기는 등불 밖에서 주기마다 체력을 깎고, 등불 안과 빛 세계에서는 깎지 않으며 등불에 닿으면 다시 처음부터 센다 */
SW_TEST_CASE( AdventureShadowWorldTest, ShadowAirDrainsOutsideTheLamps )
{
    const AdventureShadowWorldRules rules = makeRules();
    AdventureShadowWorld            world;
    const float2                    dark{ 0.0f, 0.0f };
    const float2                    lit{ 9.0f, 1.0f };
    for ( int32 step = 0; step < 50; ++step )
    {
        SW_EXPECT_EQUAL( 0, world.update( rules, dark, 0.1f, true ) ); // 빛 세계
    }
    SW_REQUIRE_TRUE( world.shift( rules, dark, true ) == AdventureWorldShift::Entered );
    int32 drained = 0;
    for ( int32 step = 0; step < 45; ++step )
    {
        drained += world.update( rules, dark, 0.1f, true ); // 4.5 초 — 2 초마다 한 번
    }
    SW_EXPECT_EQUAL( 2, drained );

    drained = 0;
    for ( int32 step = 0; step < 50; ++step )
    {
        drained += world.update( rules, lit, 0.1f, true ); // 등불 곁
    }
    SW_EXPECT_EQUAL( 0, drained );
    for ( int32 step = 0; step < 19; ++step )
    {
        drained += world.update( rules, dark, 0.1f, true ); // 등불을 떠난 뒤 1.9 초 — 아직이다
    }
    SW_EXPECT_EQUAL( 0, drained );
}

/** @brief [AdventureShadowWorldTest] 조각은 어둠 겹에서 밟을 때 한 번씩만 모이고, 모두 모아야 다 모은 것이다(조각이 없는 규칙은 다 모은 적이 없다) */
SW_TEST_CASE( AdventureShadowWorldTest, FragmentsAreCollectedOnceAndOnlyInTheShadow )
{
    AdventureShadowWorldRules rules = makeRules();
    AdventureShadowWorld      world;
    SW_EXPECT_FALSE( world.hasAllFragments( rules ) );

    AdventureShadowFragmentDef first;
    first._id                         = hashed_string( "shard_one" );
    first._at                         = float2{ 2.0f, 0.0f };
    AdventureShadowFragmentDef second = first;
    second._id                        = hashed_string( "shard_two" );
    second._at                        = float2{ 8.0f, 0.0f };
    rules._listFragment.push_back( first );
    rules._listFragment.push_back( second );

    SW_EXPECT_TRUE( world.collectFragment( rules, first._at ) == nullptr ); // 빛 세계에서는 보이지 않는다
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 0.0f, 0.0f }, false ) == AdventureWorldShift::Entered );
    const AdventureShadowFragmentDef* const pFirst = world.collectFragment( rules, first._at );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    SW_EXPECT_TRUE( pFirst->_id == first._id );
    SW_EXPECT_TRUE( world.collectFragment( rules, first._at ) == nullptr ); // 한 번만
    SW_EXPECT_EQUAL( 1, world.getFragmentCount() );
    SW_EXPECT_FALSE( world.hasAllFragments( rules ) );
    SW_REQUIRE_TRUE( world.collectFragment( rules, second._at ) != nullptr );
    SW_EXPECT_TRUE( world.hasAllFragments( rules ) );
    world.returnToLight(); // 쓰러져도 모은 것은 남는다
    SW_EXPECT_TRUE( world.hasAllFragments( rules ) );
}

/** @brief [AdventureShadowWorldTest] 틈 곁인지는 씬의 틈과 거울이 남긴 틈을 함께 본다(`_bUseCrossesPortal` 의 쓰기가 묻는다) */
SW_TEST_CASE( AdventureShadowWorldTest, PortalCheckSeesSceneAndReturnPortals )
{
    const AdventureShadowWorldRules rules = makeRules();
    AdventureShadowWorld            world;
    SW_EXPECT_TRUE( world.isAtPortal( rules, float2{ 1.0f, 0.0f } ) );
    SW_EXPECT_FALSE( world.isAtPortal( rules, float2{ 8.0f, 0.0f } ) );
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 0.0f, 0.0f }, true ) == AdventureWorldShift::Entered );
    SW_REQUIRE_TRUE( world.shift( rules, float2{ 8.0f, 0.0f }, true ) == AdventureWorldShift::Returned );
    SW_EXPECT_TRUE( world.isAtPortal( rules, float2{ 8.0f, 0.0f } ) );
}

/** @brief [AdventureShadowWorldTest] 조각이 있는데 부적 깃발이 없거나 조각 id 가 겹치면 규칙을 받지 않는다 */
SW_TEST_CASE( AdventureShadowWorldTest, FragmentRulesNeedACharmAndUniqueIDs )
{
    AdventureShadowWorldRules rules = makeRules();
    SW_EXPECT_TRUE( rules.validate() ); // 조각 없는 규칙은 부적 깃발이 없어도 된다

    AdventureShadowFragmentDef fragment;
    fragment._id = hashed_string( "shard_one" );
    rules._listFragment.push_back( fragment );
    SW_EXPECT_LOG( "Adventure.FragmentsNeedCharm" );
    SW_EXPECT_FALSE( rules.validate() );

    rules._charmFlag = test::TestRunner::declareTestFlag( "adventureTest.shadow.charm" );
    SW_EXPECT_TRUE( rules.validate() );

    rules._listFragment.push_back( fragment );
    SW_EXPECT_LOG( "Adventure.FragmentIDRepeated" );
    SW_EXPECT_FALSE( rules.validate() );
}

/** @brief [AdventureShadowWorldTest] 거울은 유물 능력의 마지막 차례이고, 쓰면 겹을 넘을지 디렉터에게 묻는다 */
SW_TEST_CASE( AdventureShadowWorldTest, MirrorIsTheLastPowerAndAsksTheDirector )
{
    AdventureRelicState       relicState;
    const AdventureRelicRules relicRules{};
    for ( int32 step = 0; step < 12; ++step )
    {
        relicState.cyclePower();
    }
    SW_REQUIRE_TRUE( relicState.getPower() == AdventurePower::Mirror );
    const AdventureRelicState::UseResult used = relicState.usePower( relicRules, float2{ 2.0f, 3.0f }, float2{ 1.0f, 0.0f } );
    SW_EXPECT_TRUE( used._result == AdventureRelicResult::MirrorRequested );
    SW_EXPECT_NEAR( 2.0f, used._point._x, 1.0e-5f );
    relicState.cyclePower();
    SW_EXPECT_TRUE( relicState.getPower() == AdventurePower::Magnet ); // 처음으로 돈다
}

SW_TEST_FILE_END()
