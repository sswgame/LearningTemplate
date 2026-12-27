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

/** @brief [RunUpgradeCatalogTest] 같은 태그의 선택지를 모으면 채운 단계가 모두 걸린다. 랭크는 세지 않고, 저주 중인 선택지는 센다. 단계의 능력치 이름도 본다 */
SW_TEST_CASE( RunUpgradeCatalogTest, TagCountBonusesStack )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog>
        <TagSet tag="iron"><Bonus count="2"><Stats armor="1"/></Bonus><Bonus count="3"><Stats armor="2" speed="1"/></Bonus></TagSet>
        <Upgrade id="plate" tags="iron" maxRank="3"/>
        <Upgrade id="helm" tags="iron,light"/>
        <Upgrade id="spike" tags="iron" curseRooms="1"/>
        <TagSet tag="light"><Bonus count="1"><Stats speed="5"/></Bonus></TagSet>
    </RunUpgradeCatalog>)",
                                                   "RunUpgradeCatalogTest" ) );
    const hashed_string armor( "armor" );
    const hashed_string speed( "speed" );
    RunBuild            build;
    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "plate" ) ) );
    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "plate" ) ) );
    StatBlock one;
    build.computeStats( catalog, one );
    SW_EXPECT_EQUAL( 1, build.countTag( catalog, hashed_string( "iron" ) ) );
    SW_EXPECT_EQUAL( 0.0f, one.getValue( armor ) );

    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "helm" ) ) );
    StatBlock two;
    build.computeStats( catalog, two );
    SW_EXPECT_EQUAL( 1.0f, two.getValue( armor ) );
    SW_EXPECT_EQUAL( 5.0f, two.getValue( speed ) );
    SW_EXPECT_EQUAL( 2, build.countTagBonuses( catalog ) );

    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "spike" ) ) );
    StatBlock three;
    build.computeStats( catalog, three );
    SW_EXPECT_EQUAL( 3.0f, three.getValue( armor ) );
    SW_EXPECT_EQUAL( 6.0f, three.getValue( speed ) );
    SW_EXPECT_EQUAL( 3, build.countTagBonuses( catalog ) );

    static constexpr const utf8* kArrNoArmor[] = { "speed" };
    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    SW_EXPECT_FALSE( catalog.validateStatNames( kArrNoArmor ) );
}

/** @brief [RunUpgradeCatalogTest] 영영 걸리지 않거나 뜻이 겹치는 태그 데이터는 읽기 오류다 */
SW_TEST_CASE( RunUpgradeCatalogTest, BrokenTagSetsAreRejected )
{
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagUnknown" );
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagBonusTier" ); // 선택지보다 많은 개수 · 같은 개수 둘
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagSetShape" );  // 같은 태그의 <TagSet> 둘
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagBonusEmpty" );
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagAcrossRuns" );
    for ( const utf8* pText : { R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="2"><Stats armor="1"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus><Bonus count="1"><Stats armor="2"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus></TagSet><TagSet tag="iron"><Bonus count="1"><Stats armor="2"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="1"/></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" kind="Permanent" tags="iron"/><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus></TagSet></RunUpgradeCatalog>)" } )
    {
        RunUpgradeCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( pText, "RunUpgradeCatalogTest" ) );
    }
}

SW_TEST_FILE_END()
