// BattleRoyaleFieldTest — 배틀로얄의 위험 지대 · 연막 가림 · 탄도 배율 · 방위, 차량의 좌석 · 연료 · 부품, 시즌 단계(nogpu).
#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleField.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleVehicle.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBattleRoyaleField )

using namespace sw;

/** @brief [BattleRoyaleFieldTest] 파편은 신관이 다 탄 걸음에 한 번 터지고, 폭격은 경고 뒤 간격마다 구역 안에 떨어진다 */
SW_TEST_CASE( BattleRoyaleFieldTest, FragBurstsOnceAndBombingKeepsDropping )
{
    BattleRoyaleThrowableDef frag;
    frag._fuse   = Duration::fromSeconds( 1 );
    frag._damage = 40.0f;
    vector<BattleRoyaleHazard> listHazard{ BattleRoyaleHazard::makeThrown( frag, float2{ 5.0f, 5.0f }, 0 ) };
    DeterministicRandom32      random( 7 );
    vector<BattleRoyaleBlast>  listBlast;
    BattleRoyaleHazard::step( listHazard, 0.5f, random, listBlast );
    SW_EXPECT_TRUE( listBlast.empty() );
    BattleRoyaleHazard::step( listHazard, 0.6f, random, listBlast );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( listBlast.size() ) );
    SW_EXPECT_TRUE( listHazard.empty() );

    BattleRoyaleBombingDef bombing;
    bombing._warning  = Duration::fromSeconds( 1 );
    bombing._duration = Duration::fromSeconds( 2 );
    bombing._interval = Duration::fromMilliseconds( 500 );
    listHazard.push_back( BattleRoyaleHazard::makeBombing( bombing, float2{ 0.0f, 0.0f } ) );
    listBlast.clear();
    for ( int32 step = 0; step < 40; ++step )
    {
        BattleRoyaleHazard::step( listHazard, 0.1f, random, listBlast );
    }
    SW_EXPECT_TRUE( listBlast.size() >= 3 );
    SW_EXPECT_TRUE( listHazard.empty() );
    for ( const BattleRoyaleBlast& blast : listBlast )
    {
        SW_EXPECT_TRUE( float2::getDistance( blast._position, float2{ 0.0f, 0.0f } ) <= bombing._radius + 1.0e-3f );
    }
}

/** @brief [BattleRoyaleFieldTest] 터진 연막만 사이의 시야를 가린다 */
SW_TEST_CASE( BattleRoyaleFieldTest, SmokeBlocksSightAfterTheFuse )
{
    BattleRoyaleThrowableDef smoke;
    smoke._type     = BattleRoyaleHazardType::Smoke;
    smoke._radius   = 2.0f;
    smoke._duration = Duration::fromSeconds( 10 );
    vector<BattleRoyaleHazard> listHazard{ BattleRoyaleHazard::makeThrown( smoke, float2{ 5.0f, 0.0f }, 0 ) };
    const float2               from{ 0.0f, 0.0f };
    const float2               to{ 10.0f, 0.0f };
    SW_EXPECT_FALSE( BattleRoyaleHazard::isSightBlocked( listHazard, from, to ) );
    listHazard.front()._delay = Duration::zero();
    SW_EXPECT_TRUE( BattleRoyaleHazard::isSightBlocked( listHazard, from, to ) );
    SW_EXPECT_FALSE( BattleRoyaleHazard::isSightBlocked( listHazard, from, float2{ 0.0f, 10.0f } ) );
}

/** @brief [BattleRoyaleFieldTest] 히트스캔은 배율 1 이고, 낙차는 엎드린 표적 · 먼 거리에서 배율을 줄이며 영점이 되돌린다 */
SW_TEST_CASE( BattleRoyaleFieldTest, BallisticsAndCompass )
{
    SW_EXPECT_EQUAL( 1.0f, BattleRoyaleField::computeBallisticScale( 100.0f, 0.0f, 1.0f, 0.0f, Radians{}, true ) );
    SW_EXPECT_EQUAL( 1.0f, BattleRoyaleField::computeBallisticScale( 22.0f, 70.0f, 1.0f, 0.0f, Radians{}, false ) );
    SW_EXPECT_TRUE( BattleRoyaleField::computeBallisticScale( 22.0f, 70.0f, 1.0f, 0.0f, Radians{}, true ) < 1.0f );
    SW_EXPECT_TRUE( BattleRoyaleField::computeBallisticScale( 60.0f, 70.0f, 1.0f, 0.0f, Radians{}, false ) < 1.0f );
    SW_EXPECT_EQUAL( 1.0f, BattleRoyaleField::computeBallisticScale( 60.0f, 70.0f, 1.0f, 60.0f, Radians{}, false ) );

    const float2 origin{ 0.0f, 0.0f };
    SW_EXPECT_TRUE( string_view( BattleRoyaleField::computeCompass( origin, float2{ 0.0f, 5.0f } ) ) == "N" );
    SW_EXPECT_TRUE( string_view( BattleRoyaleField::computeCompass( origin, float2{ -5.0f, 0.0f } ) ) == "W" );
    SW_EXPECT_TRUE( string_view( BattleRoyaleField::computeCompass( origin, float2{ 5.0f, -5.0f } ) ) == "SE" );
}

/** @brief [BattleRoyaleFieldTest] 조준 오차는 거리만큼 벌어져 표적보다 크면 배율을 줄이고, 낙차와 합쳐진다. 결함: 퍼짐 · 흔들림이 명중에 들지 않았다 */
SW_TEST_CASE( BattleRoyaleFieldTest, AimErrorLowersTheHitScale )
{
    const Radians aimError = Radians::fromDegrees( 2.0f );
    SW_EXPECT_EQUAL( 1.0f, BattleRoyaleField::computeBallisticScale( 0.0f, 0.0f, 1.0f, 0.0f, aimError, false ) );
    SW_EXPECT_EQUAL( 1.0f, BattleRoyaleField::computeBallisticScale( 10.0f, 0.0f, 1.0f, 0.0f, aimError, false ) ); // 0.35 m — 선 표적 안이다
    SW_EXPECT_TRUE( BattleRoyaleField::computeBallisticScale( 10.0f, 0.0f, 1.0f, 0.0f, aimError, true ) < 1.0f );
    SW_EXPECT_NEAR( 0.4773f, BattleRoyaleField::computeBallisticScale( 30.0f, 0.0f, 1.0f, 0.0f, aimError, false ), 1.0e-3f ); // 0.5 m / 1.048 m
    const float32 dropOnly = BattleRoyaleField::computeBallisticScale( 60.0f, 70.0f, 1.0f, 0.0f, Radians{}, false );
    SW_EXPECT_TRUE( BattleRoyaleField::computeBallisticScale( 60.0f, 70.0f, 1.0f, 0.0f, aimError, false ) < dropOnly );
}

/** @brief [BattleRoyaleFieldTest] 첫 사람이 운전석에 타고, 연료가 떨어지거나 구역 밖에 오래 두면 달리지 못한다 */
SW_TEST_CASE( BattleRoyaleFieldTest, VehicleSeatsFuelAndDamage )
{
    BattleRoyaleVehicleDef def;
    def._seats                  = 2;
    BattleRoyaleVehicle vehicle = BattleRoyaleVehicle::makeAt( def, float2{ 0.0f, 0.0f } );
    SW_EXPECT_TRUE( vehicle.board( 0, def ) );
    SW_EXPECT_TRUE( vehicle.board( 1, def ) );
    SW_EXPECT_FALSE( vehicle.board( 2, def ) );
    SW_EXPECT_EQUAL( 0, vehicle._driver );
    SW_EXPECT_FALSE( vehicle.switchSeat( 1 ) ); // 운전석이 차 있다
    SW_EXPECT_TRUE( vehicle.switchSeat( 0 ) );
    SW_EXPECT_TRUE( vehicle.switchSeat( 1 ) );
    SW_EXPECT_EQUAL( 1, vehicle._driver );
    SW_EXPECT_TRUE( vehicle.leave( 1 ) );
    SW_EXPECT_FALSE( vehicle.leave( 1 ) );

    SW_EXPECT_EQUAL( def._speed, vehicle.computeSpeed( def ) );
    vehicle.consumeFuel( def, def._fuel * 2.0f );
    SW_EXPECT_EQUAL( 0.0f, vehicle.computeSpeed( def ) );
    vehicle.addFuel( def, def._fuel * 2.0f );
    SW_EXPECT_EQUAL( def._fuel, vehicle._fuel );

    DeterministicRandom32 random( 7 );
    for ( int32 step = 0; step < 1000; ++step )
    {
        vehicle.applyZoneDamage( def, 0.1f, random );
    }
    SW_EXPECT_EQUAL( 0.0f, vehicle._fuel );
    SW_EXPECT_EQUAL( BattleRoyaleVehicle::kTireCount, vehicle.countBrokenTires( def ) );
}

/** @brief [BattleRoyaleFieldTest] 시즌 경험치는 판 · 처치 · 승리의 합이고 단계는 상한에서 멈춘다 */
SW_TEST_CASE( BattleRoyaleFieldTest, SeasonExperienceAndTier )
{
    const BattleRoyaleSeasonDef season;
    SW_EXPECT_EQUAL( int64{ 500 }, season.computeMatchXP( 2, true ) );
    SW_EXPECT_EQUAL( 2, season.computeTier( 400 ) );
    SW_EXPECT_EQUAL( season._maxTier, season.computeTier( 1000000 ) );
}

/** @brief [BattleRoyaleFieldTest] 단계 보상의 합은 오른 단계 가운데 그 줄의 범위에 든 것만 센다. 결함: 단계만 내고 보상 줄이 없었다 */
SW_TEST_CASE( BattleRoyaleFieldTest, SeasonRewardTotalsTheTiersReached )
{
    BattleRoyaleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<BattleRoyaleCatalog mapSize="50">
  <Zone><Phase wait="1" shrink="1" ratio="0.5" damage="1"/></Zone>
  <Season matchesStat="matches" winsStat="wins" killsStat="kills" xpStat="xp" tierStat="tier" xpPerTier="100" maxTier="5">
    <Reward firstTier="1" lastTier="5" value="money" amount="10"/>
    <Reward firstTier="3" lastTier="3" value="honor" amount="2"/>
  </Season>
</BattleRoyaleCatalog>)",
                                                   "BattleRoyaleFieldTest" ) );
    const BattleRoyaleSeasonDef& season = catalog.getSeasonSettings();
    SW_EXPECT_EQUAL( 100, season._xpPerTier );
    SW_REQUIRE_EQUAL( size_t( 2 ), season._listReward.size() );
    const BattleRoyaleSeasonRewardDef& everyTier  = season._listReward[0];
    const BattleRoyaleSeasonRewardDef& singleTier = season._listReward[1];
    SW_EXPECT_EQUAL( hashed_string( "honor" ), singleTier._value );
    SW_EXPECT_EQUAL( int64{ 0 }, everyTier.computeTotalAmount( 0 ) );
    SW_EXPECT_EQUAL( int64{ 30 }, everyTier.computeTotalAmount( 3 ) );
    SW_EXPECT_EQUAL( int64{ 0 }, singleTier.computeTotalAmount( 2 ) );
    SW_EXPECT_EQUAL( int64{ 2 }, singleTier.computeTotalAmount( 3 ) );
    SW_EXPECT_EQUAL( int64{ 2 }, singleTier.computeTotalAmount( 5 ) );
    SW_EXPECT_EQUAL( int64{ 50 }, everyTier.computeTotalAmount( 9 ) ); // 줄의 범위 밖은 세지 않는다
}

/** @brief [BattleRoyaleFieldTest] 시즌 통계 이름은 카탈로그가 정한다 — 하나라도 빠진 `<Season>` 은 파일째 거절하고, 시즌이 없는 카탈로그는 적지 않은 것이다 */
SW_TEST_CASE( BattleRoyaleFieldTest, SeasonStatNamesAreRequired )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    BattleRoyaleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<BattleRoyaleCatalog mapSize="50"><Zone><Phase wait="1" shrink="1" ratio="0.5" damage="1"/></Zone></BattleRoyaleCatalog>)", "plain" ) );
    SW_EXPECT_FALSE( catalog.getSeasonSettings().isDeclared() );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<BattleRoyaleCatalog mapSize="50">
  <Zone><Phase wait="1" shrink="1" ratio="0.5" damage="1"/></Zone>
  <Season matchesStat="matches" winsStat="wins" killsStat="kills" xpStat="xp"/>
</BattleRoyaleCatalog>)",
                                                   "missing" ) );
}

/** @brief [BattleRoyaleFieldTest] 출하 섬의 시즌 통계 다섯은 허브 통계 표의 행이다 — 표에서 이름을 바꾸면 여기서 진다 */
SW_TEST_CASE( BattleRoyaleFieldTest, ShippedSeasonStatsAreRowsOfTheHubStatTable )
{
    const shared_ptr<const BattleRoyaleCatalog> pCatalog = SharedAssetCache<BattleRoyaleCatalog>::load( "game/definitions/battle_royale/island.battleroyale.xml" ).snapshot();
    const shared_ptr<const StatCatalog>         pStats   = SharedAssetCache<StatCatalog>::load( "game/definitions/hub/hub.stats.xml" ).snapshot();
    SW_REQUIRE_TRUE( pCatalog != nullptr );
    SW_REQUIRE_TRUE( pStats != nullptr );
    const BattleRoyaleSeasonDef& season = pCatalog->getSeasonSettings();
    SW_REQUIRE_TRUE( season.isDeclared() );
    for ( const hashed_string* const pStat : { &season._matchesStat, &season._winsStat, &season._killsStat, &season._xpStat, &season._tierStat } )
    {
        SW_EXPECT_TRUE( pStats->findStat( *pStat ) != nullptr );
    }
}

SW_TEST_FILE_END()
