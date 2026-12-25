#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Framework/TestCaseRegistration.h"

// RunUpgradeCatalog · RunBuild — 선행을 채워야 합동 축복 · 진화가 나오고, 배타 · 제외 · 최대 랭크는 뽑기에서 빠지며, 진화는 원래 무기를 대신하고,
// 랭크 값은 `<Stats>` + `<PerRank>`×(랭크-1) 이고, 죽음 대사는 순서대로 이어진다.
SW_TEST_FILE_BEGIN( TestRunUpgradeCatalog )

using namespace sw;

namespace
{
    constexpr const utf8* kRunCatalogXML = R"(<RunUpgradeCatalog>
        <Upgrade id="whip" kind="Weapon" maxRank="2"><Stats damage="10"/><PerRank damage="3"/></Upgrade>
        <Upgrade id="heart" kind="Passive"><Stats health="20"/></Upgrade>
        <Upgrade id="bloody_whip" kind="Evolution" requires="whip:2,heart" replaces="whip"><Stats damage="30"/></Upgrade>
        <Upgrade id="gale" kind="Boon" family="wind"><Stats speed="1"/></Upgrade>
        <Upgrade id="tide" kind="Boon" family="sea"><Stats speed="1"/></Upgrade>
        <Upgrade id="storm" kind="Boon" requires="gale,tide"><Stats damage="5"/></Upgrade>
        <Upgrade id="calm" kind="Boon" excludes="gale"><Stats health="5"/></Upgrade>
        <Upgrade id="hard" kind="Condition" maxRank="3" heat="2"><Stats enemyHealth="0.5"/></Upgrade>
        <Line text="one"/><Line text="two"/>
    </RunUpgradeCatalog>)";
} // namespace

SW_TEST_CASE( RunUpgradeCatalogTest, RequirementsEvolutionAndExclusion )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRunCatalogXML, "RunUpgradeCatalogTest" ) );

    RunBuild build;
    SW_EXPECT_FALSE( build.take( catalog, hashed_string( "storm" ) ) );
    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "whip" ) ) );
    SW_EXPECT_FALSE( build.take( catalog, hashed_string( "bloody_whip" ) ) );
    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "whip" ) ) );
    SW_EXPECT_FALSE( build.take( catalog, hashed_string( "whip" ) ) );
    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "heart" ) ) );

    StatBlock stats;
    build.computeStats( catalog, stats );
    SW_EXPECT_EQUAL( 13.0f, stats.getValue( hashed_string( "damage" ) ) );

    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "bloody_whip" ) ) );
    SW_EXPECT_EQUAL( 0, build.getRank( hashed_string( "whip" ) ) );
    SW_EXPECT_FALSE( build.take( catalog, hashed_string( "whip" ) ) );

    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "gale" ) ) );
    SW_EXPECT_FALSE( build.take( catalog, hashed_string( "calm" ) ) );
    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "tide" ) ) );
    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "storm" ) ) );

    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "hard" ) ) );
    SW_EXPECT_TRUE( build.take( catalog, hashed_string( "hard" ) ) );
    SW_EXPECT_EQUAL( 4, build.computeHeat( catalog ) );
}

SW_TEST_CASE( RunUpgradeCatalogTest, RollSkipsUnavailableAndDeathLinesContinue )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRunCatalogXML, "RunUpgradeCatalogTest" ) );

    RunBuild build;
    build.banish( hashed_string( "gale" ) );
    DeterministicRandom32 random( 11 );
    vector<hashed_string> listPick;
    // 제외한 gale 과 선행이 없는 storm 은 나오지 않아 tide · calm 둘뿐이다
    build.roll( catalog, RunBuild::makeMask( RunUpgradeKind::Boon ), 8, random, listPick );
    SW_EXPECT_EQUAL( size_t{ 2 }, listPick.size() );

    SW_EXPECT_TRUE( catalog.findDeathDialogue( 0 ) == nullptr );
    SW_REQUIRE_TRUE( catalog.findDeathDialogue( 1 ) != nullptr );
    SW_EXPECT_TRUE( catalog.findDeathDialogue( 1 )->_text == "one" );
    SW_EXPECT_TRUE( catalog.findDeathDialogue( 9 )->_text == "two" );
}

SW_TEST_CASE( RunUpgradeCatalogTest, CursedBoonTurnsIntoBlessingAfterRooms )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog>
        <Upgrade id="chaos" curseRooms="2"><Curse health="-10"/><Stats damage="7"/></Upgrade>
    </RunUpgradeCatalog>)",
                                                   "RunUpgradeCatalogTest" ) );
    RunBuild build;
    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "chaos" ) ) );
    StatBlock cursed;
    build.computeStats( catalog, cursed );
    SW_EXPECT_EQUAL( -10.0f, cursed.getValue( hashed_string( "health" ) ) );
    SW_EXPECT_EQUAL( 0.0f, cursed.getValue( hashed_string( "damage" ) ) );

    build.clearRoom();
    build.clearRoom();
    SW_EXPECT_EQUAL( 0, build.getCurseRooms( hashed_string( "chaos" ) ) );
    StatBlock blessed;
    build.computeStats( catalog, blessed );
    SW_EXPECT_EQUAL( 7.0f, blessed.getValue( hashed_string( "damage" ) ) );
}

/** @brief [RunUpgradeCatalogTest] 랭크 1 · 랭크마다 · 저주의 능력치 이름을 모두 본다 */
SW_TEST_CASE( RunUpgradeCatalogTest, EveryStatBlockIsCheckedForUnknownNames )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog>
        <Upgrade id="whip" maxRank="2" curseRooms="1"><Stats damage="10"/><PerRank speed="3"/><Curse health="-1"/></Upgrade>
    </RunUpgradeCatalog>)",
                                                   "RunUpgradeCatalogTest" ) );
    static constexpr const utf8* kArrAll[] = { "damage", "speed", "health" };
    SW_EXPECT_TRUE( catalog.validateStatNames( kArrAll ) );

    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    static constexpr const utf8* kArrNoBase[]  = { "speed", "health" };
    static constexpr const utf8* kArrNoRank[]  = { "damage", "health" };
    static constexpr const utf8* kArrNoCurse[] = { "damage", "speed" };
    SW_EXPECT_FALSE( catalog.validateStatNames( kArrNoBase ) );
    SW_EXPECT_FALSE( catalog.validateStatNames( kArrNoRank ) );
    SW_EXPECT_FALSE( catalog.validateStatNames( kArrNoCurse ) );
}

SW_TEST_FILE_END()
