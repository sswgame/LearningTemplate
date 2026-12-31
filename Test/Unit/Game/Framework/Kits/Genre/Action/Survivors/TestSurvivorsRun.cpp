#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Survivors/SurvivorsRun.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Progression/RunAccountProgressTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

// SurvivorsRun — 적 수천의 걸음은 같은 씨앗이면 같고, 처치한 적의 보석을 빨아들이면 레벨이 올라 선택지가 나오며,
// 접촉 피해는 최대 체력도 깎고, 죽어서 번 금화로 산 영구 강화는 다음 판에 남는다.
SW_TEST_FILE_BEGIN( TestSurvivorsRun )

using namespace sw;

namespace
{
    /** @struct SurvivorsRunTestAccess @brief `SurvivorsRun` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SurvivorsRunTestAccess
    {
        static constexpr const utf8* kGetGemCount = "getGemCount";

        static int32 getGemCount( const SurvivorsRun& self ) { return test::ReflectedMethod<int32()>::call( self, kGetGemCount ); }
    };

    constexpr const utf8* kSurvivorsCatalogXML = R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest" maxRank="5"><Stats damage="10" cooldown="0.5" range="3" count="1"/><PerRank damage="3"/></Upgrade>
        <Upgrade id="heart" type="Passive" maxRank="3"><Stats maxHP="20"/></Upgrade>
        <Upgrade id="lamp" type="Permanent" maxRank="3" price="1"><Stats maxHP="30"/></Upgrade>
    </RunUpgradeCatalog>)";

    SurvivorsRules makeRules()
    {
        SurvivorsRules rules;
        rules._playerHP          = 100.0f;
        rules._playerSpeed       = 4.0f;
        rules._arenaHalfExtent   = 50.0f;
        rules._contactRadius     = 0.5f;
        rules._pickupRadius      = 0.7f;
        rules._magnetRadius      = 4.0f;
        rules._gemSpeed          = 20.0f;
        rules._spawnRadius       = 10.0f;
        rules._maxEnemyCount     = 5000;
        rules._enemyHP           = 10.0f;
        rules._gemXP             = 5;
        rules._eliteScale        = 2.0f;
        rules._hordeScale        = 1.0f;
        rules._segmentTime       = 600.0f;
        rules._floorCount        = 3;
        rules._columnCount       = 3;
        rules._pathCount         = 2;
        rules._killsPerGold      = 1;
        rules._xpBase            = 5.0f;
        rules._maxLevel          = 20;
        rules._startWeaponID     = hashed_string( "knife" );
        return rules;
    }
} // namespace

SW_TEST_CASE( SurvivorsRunTest, ThousandsOfEnemiesStepDeterministically )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kSurvivorsCatalogXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules = makeRules();
    rules._enemySpeed    = 2.0f;
    rules._spawnPerSecond = 500.0f;

    SurvivorsRun first;
    SurvivorsRun second;
    for ( SurvivorsRun* pRun : { &first, &second } )
    {
        SW_REQUIRE_TRUE( pRun->initialize( catalog, rules, 7 ) );
        SW_REQUIRE_TRUE( pRun->choose( catalog, rules, SurvivorsRun::kStartSlot ) );
        for ( int32 index = 0; index < 3000; ++index )
        {
            SW_REQUIRE_TRUE( pRun->spawnEnemy( rules, float2{ 20.0f + static_cast<float32>( index % 60 ), static_cast<float32>( index / 60 ) }, false ) );
        }
        pRun->update( catalog, rules, 1.0f, float2{} );
    }
    SW_EXPECT_TRUE( first.getEnemyCount() > 3000 );
    SW_EXPECT_EQUAL( first.getEnemyCount(), second.getEnemyCount() );
    SW_EXPECT_TRUE( first.getEnemies().back()._position._x == second.getEnemies().back()._position._x );
}

/** @brief [SurvivorsRunTest] 적 수천의 이동 · 두 무기(범위 · 가까운 여럿) · 보석 줍기는 한 스레드로 돌든 워커로 나누든 걸음마다 상태 바이트가 같다 */
SW_TEST_CASE( SurvivorsRunTest, WorkersGiveTheSameStateBytes )
{
    constexpr const utf8* kTwoWeaponXML = R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest"><Stats damage="10" cooldown="0.1" range="12" count="200"/></Upgrade>
        <Upgrade id="aura" type="Weapon" behavior="area"><Stats damage="4" cooldown="0.2" range="6"/></Upgrade>
    </RunUpgradeCatalog>)";
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kTwoWeaponXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules  = makeRules();
    rules._enemySpeed     = 3.0f;
    rules._spawnPerSecond = 200.0f;
    rules._magnetRadius   = 9.0f;
    rules._gemSpeed       = 30.0f;
    rules._xpBase         = 1000000.0f; // 선택지로 멈추지 않는다

    SurvivorsRun serial;
    SurvivorsRun worker;
    for ( SurvivorsRun* pRun : { &serial, &worker } )
    {
        SW_REQUIRE_TRUE( pRun->initialize( catalog, rules, 11 ) );
        SW_REQUIRE_TRUE( pRun->choose( catalog, rules, SurvivorsRun::kStartSlot ) );
        SW_REQUIRE_TRUE( pRun->takeUpgrade( catalog, rules, hashed_string( "aura" ), 1 ) );
        for ( int32 index = 0; index < 1500; ++index )
        {
            SW_REQUIRE_TRUE( pRun->spawnEnemy( rules, float2{ static_cast<float32>( index % 50 ) - 25.0f, static_cast<float32>( index / 50 ) - 15.0f }, index % 7 == 0 ) );
        }
    }
    for ( int32 stepIndex = 0; stepIndex < 40; ++stepIndex )
    {
        serial.update( catalog, rules, SurvivorsRun::kStepSeconds, float2{ 1.0f, 0.0f } );
        {
            const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
            worker.update( catalog, rules, SurvivorsRun::kStepSeconds, float2{ 1.0f, 0.0f } );
        }
        SW_REQUIRE_TRUE( StateBytesTestUtil::hasSameState( serial, worker ) );
    }
    SW_EXPECT_TRUE( serial.getKillCount() > 100 );
    SW_EXPECT_TRUE( serial.getCollectedGemCount() > 0 );
    SW_EXPECT_EQUAL( serial.getCollectedGemCount(), worker.getCollectedGemCount() );
}

SW_TEST_CASE( SurvivorsRunTest, GemsAreAbsorbedAndLevelUpOffersChoices )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kSurvivorsCatalogXML, "SurvivorsRunTest" ) );
    const SurvivorsRules rules = makeRules();

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 3 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
    SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ 2.0f, 0.0f }, false ) );
    run.update( catalog, rules, 0.5f, float2{} );

    SW_EXPECT_EQUAL( 1, run.getKillCount() );
    SW_EXPECT_EQUAL( 0, SurvivorsRunTestAccess::getGemCount( run ) );
    SW_EXPECT_EQUAL( 1, run.getCollectedGemCount() );
    SW_EXPECT_EQUAL( 2, run.getLevel() );
    SW_REQUIRE_TRUE( run.getPhase() == SurvivorsPhase::LevelUp );

    SurvivorsRun restored;
    SW_REQUIRE_TRUE( StateBytesTestUtil::roundTrips( run, restored ) );
    SW_EXPECT_EQUAL( 0, restored.getCollectedGemCount() ); // 그림용 값이라 상태에 싣지 않는다 — 뷰는 늘어난 만큼만 읽는다
    SW_EXPECT_TRUE( restored.getPhase() == SurvivorsPhase::LevelUp );
    SW_EXPECT_EQUAL( 2, restored.getLevel() );
    SW_EXPECT_EQUAL( run.getChoices().size(), restored.getChoices().size() );

    SW_REQUIRE_TRUE( restored.choose( catalog, rules, 0 ) );
    SW_EXPECT_TRUE( restored.getPhase() == SurvivorsPhase::Playing );
}

/**
 * @brief [SurvivorsRunTest] 보석 상한을 넘겨도 경험치 합이 줄지 않는다
 */
SW_TEST_CASE( SurvivorsRunTest, OverflowingGemsKeepTheirExperience )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kSurvivorsCatalogXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules = makeRules();
    rules._maxEnemyCount = 2;
    rules._magnetRadius  = 0.0f;
    rules._xpBase        = 1000.0f;

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 3 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
    for ( int32 kill = 1; kill <= 4; ++kill )
    {
        SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ 2.0f, 0.0f }, false ) );
        run.update( catalog, rules, 0.6f, float2{} );
        SW_REQUIRE_EQUAL( kill, run.getKillCount() );
    }
    SW_EXPECT_EQUAL( 2, SurvivorsRunTestAccess::getGemCount( run ) );
    int32 totalXP = 0;
    for ( const SurvivorsGem& gem : run.getGems() )
    {
        totalXP += gem._xp;
    }
    SW_EXPECT_EQUAL( 4 * rules._gemXP, totalXP );
}

/**
 * @brief [SurvivorsRunTest] `nearest` 무기는 가까운 적부터 `count` 마리를 친다
 */
SW_TEST_CASE( SurvivorsRunTest, NearestWeaponHitsTheClosestFew )
{
    constexpr const utf8* kFanXML = R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest"><Stats damage="10" cooldown="5" range="6" count="2"/></Upgrade>
    </RunUpgradeCatalog>)";
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kFanXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules = makeRules();
    rules._magnetRadius  = 0.0f;

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 3 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
    for ( const float32 x : { 5.0f, 2.0f, 4.0f, 3.0f } )
    {
        SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ x, 0.0f }, false ) );
    }
    run.update( catalog, rules, SurvivorsRun::kStepSeconds, float2{} );
    SW_REQUIRE_EQUAL( 2, run.getEnemyCount() );
    for ( const SurvivorsEnemy& enemy : run.getEnemies() )
    {
        SW_EXPECT_TRUE( enemy._position._x > 3.5f );
    }
}

/**
 * @brief [SurvivorsRunTest] 지도를 긋지 못하면 판이 열리지 않고 준비 단계에서 다시 고를 수 있다
 */
SW_TEST_CASE( SurvivorsRunTest, RefusedMapLeavesThePreparationOpen )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kSurvivorsCatalogXML, "SurvivorsRunTest" ) );
    const SurvivorsRules rules  = makeRules();
    SurvivorsRules       broken = rules;
    broken._columnCount         = 0;

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 3 ) );
    const size_t choiceCount = run.getChoices().size();
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    SW_EXPECT_FALSE( run.choose( catalog, broken, SurvivorsRun::kStartSlot ) );
    SW_EXPECT_TRUE( run.getPhase() == SurvivorsPhase::Prepare );
    SW_EXPECT_EQUAL( choiceCount, run.getChoices().size() );
    SW_EXPECT_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
}

SW_TEST_CASE( SurvivorsRunTest, WoundDeathAndPermanentUpgrade )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kSurvivorsCatalogXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules         = makeRules();
    rules._enemyDamagePerSecond = 60.0f;
    rules._woundRatio           = 0.5f;
    rules._xpBase               = 100.0f;

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 5 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
    // 사거리 안의 적 하나를 첫 걸음에 잡는다(금화 1).
    SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ 2.0f, 0.0f }, false ) );
    run.update( catalog, rules, SurvivorsRun::kStepSeconds, float2{} );
    SW_EXPECT_EQUAL( 1, run.getKillCount() );

    for ( int32 index = 0; index < 200; ++index )
    {
        SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{}, false ) );
    }
    run.update( catalog, rules, SurvivorsRun::kStepSeconds, float2{} );
    SW_EXPECT_TRUE( run.getPlayerMaxHP() < 100.0f );
    SW_REQUIRE_TRUE( run.getPhase() == SurvivorsPhase::Fallen );
    SW_EXPECT_EQUAL( 1, run.getDeathCount() );
    SW_EXPECT_EQUAL( 1, run.getGold() );

    SW_REQUIRE_TRUE( run.choose( catalog, rules, 0 ) );
    SW_REQUIRE_TRUE( run.getPhase() == SurvivorsPhase::Prepare );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, 1 ) ); // [시작, lamp]
    SW_EXPECT_EQUAL( 0, run.getGold() );
    SW_EXPECT_FALSE( run.choose( catalog, rules, 1 ) );

    SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
    SW_EXPECT_EQUAL( 130.0f, run.getPlayerMaxHP() );
    SW_EXPECT_EQUAL( 130.0f, run.getPlayerHP() );
}

SW_TEST_CASE( SurvivorsRunTest, PathsLeadToVictory )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kSurvivorsCatalogXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules = makeRules();
    rules._segmentTime   = 1.0f;

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 9 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
    int32 pathCount = 0;
    for ( int32 segment = 0; segment < rules._floorCount; ++segment )
    {
        run.update( catalog, rules, 1.5f, float2{} );
        if ( run.getPhase() != SurvivorsPhase::Path )
            break;
        SW_REQUIRE_TRUE( run.choose( catalog, rules, 0 ) );
        ++pathCount;
    }
    SW_EXPECT_EQUAL( rules._floorCount - 1, pathCount );
    SW_EXPECT_TRUE( run.getPhase() == SurvivorsPhase::Victory );
}

/** @brief [SurvivorsRunTest] 켠 열기는 적의 체력을 올리고 정예 배율과 곱해지며, 처음 넘긴 열기는 승리에 금화를 더 준다 */
SW_TEST_CASE( SurvivorsRunTest, HeatHardensEnemiesAndPaysAFirstClearBounty )
{
    constexpr const utf8* kHeatXML = R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest"><Stats damage="10" cooldown="0.5" range="3" count="1"/></Upgrade>
        <Upgrade id="hide" type="Condition" maxRank="3" heat="1"><Stats enemyHealth="0.3"/></Upgrade>
    </RunUpgradeCatalog>)";
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kHeatXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules   = makeRules();
    rules._segmentTime     = 1.0f;
    rules._eliteScale      = 5.0f;
    rules._heatBountyGold  = 50;

    for ( const int32 heat : { 0, 1 } )
    {
        SurvivorsRun run;
        SW_REQUIRE_TRUE( run.initialize( catalog, rules, 9 ) );
        if ( heat == 1 )
            SW_REQUIRE_TRUE( run.choose( catalog, rules, 1 ) ); // [시작, hide]
        SW_EXPECT_EQUAL( heat, run.getHeat( catalog ) );
        SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
        const float32 healthScale = heat == 1 ? 1.3f : 1.0f;
        SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ 45.0f, 45.0f }, false ) );
        SW_EXPECT_NEAR( 10.0f * healthScale, run.getEnemies().back()._hp, 1.0e-3f );
        SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ 45.0f, 45.0f }, true ) );
        SW_EXPECT_NEAR( 50.0f * healthScale, run.getEnemies().back()._hp, 1.0e-3f );

        for ( int32 segment = 0; segment < rules._floorCount; ++segment )
        {
            run.update( catalog, rules, 1.5f, float2{} );
            if ( run.getPhase() == SurvivorsPhase::Path )
                SW_REQUIRE_TRUE( run.choose( catalog, rules, 0 ) );
        }
        SW_REQUIRE_TRUE( run.getPhase() == SurvivorsPhase::Victory );
        SW_EXPECT_EQUAL( rules._heatBountyGold * heat + run.getKillCount() / rules._killsPerGold, run.getGold() );
    }
}

SW_TEST_CASE( SurvivorsRunTest, EvolutionReplacesWeaponAndBanishCannotStall )
{
    constexpr const utf8* kEvolutionXML = R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest"><Stats damage="10" cooldown="0.2" range="3" count="1"/></Upgrade>
        <Upgrade id="heart" type="Passive"><Stats maxHP="20"/></Upgrade>
        <Upgrade id="star" type="Evolution" behavior="nearest" replaces="knife"><Require id="knife" rank="1"/><Require id="heart"/><Stats damage="30" cooldown="0.2" range="6" count="1"/></Upgrade>
    </RunUpgradeCatalog>)";
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kEvolutionXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules = makeRules();
    rules._banishCount   = 1;

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 4 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
    SurvivorsRun banished = run;
    for ( int32 pick = 0; pick < 2; ++pick )
    {
        SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ 2.0f, 0.0f }, false ) );
        run.update( catalog, rules, 0.5f, float2{} );
        SW_REQUIRE_TRUE( run.getPhase() == SurvivorsPhase::LevelUp );
        SW_REQUIRE_TRUE( run.choose( catalog, rules, 0 ) );
    }
    SW_EXPECT_EQUAL( 0, run.getBuild().getRank( hashed_string( "knife" ) ) );
    SW_EXPECT_EQUAL( 1, run.getBuild().getRank( hashed_string( "star" ) ) );
    // 단검 사거리(3) 밖의 적을 진화 무기가 잡는다.
    SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{ 5.0f, 0.0f }, false ) );
    run.update( catalog, rules, 0.5f, float2{} );
    SW_EXPECT_EQUAL( 3, run.getKillCount() );

    SW_REQUIRE_TRUE( banished.spawnEnemy( rules, float2{ 2.0f, 0.0f }, false ) );
    banished.update( catalog, rules, 0.5f, float2{} );
    SW_REQUIRE_TRUE( banished.getPhase() == SurvivorsPhase::LevelUp );
    SW_REQUIRE_TRUE( banished.banish( catalog, 0 ) );
    SW_EXPECT_TRUE( banished.getPhase() == SurvivorsPhase::Playing );
}

SW_TEST_CASE( SurvivorsRunTest, KeepsakeGrowsWithEachRunCarried )
{
    constexpr const utf8* kKeepsakeXML = R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest"><Stats damage="10" cooldown="0.2" range="3" count="1"/></Upgrade>
        <Upgrade id="bell" type="Keepsake" maxRank="2"><Stats maxHP="10"/><PerRank maxHP="10"/></Upgrade>
    </RunUpgradeCatalog>)";
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kKeepsakeXML, "SurvivorsRunTest" ) );
    SurvivorsRules rules         = makeRules();
    rules._enemyDamagePerSecond = 600.0f;
    rules._xpBase               = 100.0f;

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 6 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, 1 ) ); // [시작, bell]
    // 랭크는 판을 끝낼 때마다 오르고 최대(2)에서 멈춘다.
    for ( const float32 maxHP : { 110.0f, 120.0f, 120.0f } )
    {
        SW_REQUIRE_TRUE( run.choose( catalog, rules, SurvivorsRun::kStartSlot ) );
        SW_EXPECT_EQUAL( maxHP, run.getPlayerMaxHP() );
        for ( int32 index = 0; index < 200; ++index )
        {
            SW_REQUIRE_TRUE( run.spawnEnemy( rules, float2{}, false ) );
        }
        run.update( catalog, rules, SurvivorsRun::kStepSeconds, float2{} );
        SW_REQUIRE_TRUE( run.getPhase() == SurvivorsPhase::Fallen );
        SW_REQUIRE_TRUE( run.choose( catalog, rules, 0 ) );
    }
    SW_EXPECT_EQUAL( 2, run.getKeepsakeRank() );
}

/** @brief [SurvivorsRunTest] 판이 읽지 않는 능력치를 적은 카탈로그로는 판을 열지 않는다. 고르고도 아무 일이 없던 선택지다 */
SW_TEST_CASE( SurvivorsRunTest, UpgradeStatNothingReadsRefusesTheRun )
{
    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest"><Stats damage="10" cooldown="0.2" range="3" count="1"/></Upgrade>
        <Upgrade id="horde" type="Condition" heat="2"><Stats spawn="1"/></Upgrade>
    </RunUpgradeCatalog>)",
                                                   "SurvivorsRunTest" ) );
    SurvivorsRun run;
    SW_EXPECT_FALSE( run.initialize( catalog, makeRules(), 2 ) );
}

SW_TEST_CASE( SurvivorsRunTest, AccountProgressRoundTripAndRefusal )
{
    constexpr const utf8* kProgressXML = R"(<RunUpgradeCatalog>
        <Upgrade id="knife" type="Weapon" behavior="nearest"><Stats damage="10" cooldown="0.2" range="3" count="1"/></Upgrade>
        <Upgrade id="lamp" type="Permanent" maxRank="3" price="1"><Stats maxHP="30"/></Upgrade>
        <Upgrade id="horde" type="Condition" heat="2"><Stats spawnRate="1"/></Upgrade>
        <Upgrade id="bell" type="Keepsake" maxRank="2"><Stats maxHP="10"/></Upgrade>
    </RunUpgradeCatalog>)";
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kProgressXML, "SurvivorsRunTest" ) );
    const SurvivorsRules rules = makeRules();

    SurvivorsRun run;
    SW_REQUIRE_TRUE( run.initialize( catalog, rules, 2 ) );
    SW_REQUIRE_TRUE( run.choose( catalog, rules, 1 ) ); // [시작, bell, horde, lamp]
    SW_REQUIRE_TRUE( run.choose( catalog, rules, 2 ) );
    SW_EXPECT_EQUAL( 2, run.getHeat( catalog ) );

    RunAccountProgress saved = run.captureProgress();
    saved._gold              = 4;
    Archive written;
    saved.writeState( written );
    RunAccountProgress read;
    Archive            reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( read.readState( reading ) );
    SW_REQUIRE_TRUE( RunAccountProgressTestAccess::isAllowed( read, catalog ) );
    SurvivorsRun reopened;
    SW_REQUIRE_TRUE( reopened.initialize( catalog, rules, 2 ) );
    reopened.applyProgress( catalog, read );
    SW_EXPECT_EQUAL( 4, reopened.getGold() );
    SW_EXPECT_EQUAL( 2, reopened.getHeat( catalog ) );
    SW_EXPECT_EQUAL( 1, reopened.getKeepsakeRank() );
    SW_REQUIRE_TRUE( reopened.choose( catalog, rules, 2 ) ); // 최대 랭크에서 다시 고르면 끈다
    SW_EXPECT_EQUAL( 0, reopened.getHeat( catalog ) );

    // 영구 강화는 값 그대로 물린다: 4 금화에서 1 을 내고 샀다가 돌려받는다
    SW_REQUIRE_TRUE( reopened.choose( catalog, rules, 3 ) );
    SW_EXPECT_EQUAL( 3, reopened.getGold() );
    SW_REQUIRE_TRUE( reopened.getChoices().size() == 5 ); // [시작, bell, horde, lamp, 환불]
    SW_REQUIRE_TRUE( reopened.choose( catalog, rules, 4 ) );
    SW_EXPECT_EQUAL( 4, reopened.getGold() );
    SW_EXPECT_EQUAL( 0, reopened.getPermanent().getRank( hashed_string( "lamp" ) ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( 4 ), reopened.getChoices().size() );

    // 카탈로그로 닿을 수 없는 값: 최대 초과, 0 랭크, 다른 종류, 모르는 id, 중복, 인연에 없는 장신구
    const hashed_string lamp( "lamp" );
    const hashed_string keepsake( "bell" );
    for ( const vector<SkillRank>& listBad : { vector<SkillRank>{ { lamp, 4 } }, vector<SkillRank>{ { lamp, 0 } }, vector<SkillRank>{ { hashed_string( "horde" ), 1 } },
                                               vector<SkillRank>{ { hashed_string( "ghost" ), 1 } }, vector<SkillRank>{ { lamp, 1 }, { lamp, 1 } } } )
    {
        RunAccountProgress refused;
        refused._permanent._listRank = listBad;
        SW_EXPECT_FALSE( RunAccountProgressTestAccess::isAllowed( refused, catalog ) );
    }
    RunAccountProgress emptyBond;
    emptyBond._keepsakeID = keepsake;
    SW_EXPECT_FALSE( RunAccountProgressTestAccess::isAllowed( emptyBond, catalog ) );

    // 바이트가 틀리면 상태는 그대로다: 잘린 바이트, 음수 금화
    RunAccountProgress kept;
    kept._gold = 7;
    Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( kept.readState( truncated ) );
    saved._gold = -1;
    Archive negative;
    saved.writeState( negative );
    Archive negativeReading( negative.getData(), negative.getSize() );
    SW_EXPECT_FALSE( kept.readState( negativeReading ) );
    SW_EXPECT_EQUAL( 7, kept._gold );
}

SW_TEST_FILE_END()
