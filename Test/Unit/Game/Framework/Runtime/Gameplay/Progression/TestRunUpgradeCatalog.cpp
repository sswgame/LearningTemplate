#include "pch.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Progression/RunBuildTestAccess.h"

// RunUpgradeCatalog · RunBuild — 선행을 채워야 합동 축복 · 진화가 나오고, 배타 · 제외 · 최대 랭크는 뽑기에서 빠지며, 진화는 원래 무기를 대신하고,
// 랭크 값은 `<Stats>` + `<PerRank>`×(랭크-1) 이고, 죽음 대사는 순서대로 이어진다.
SW_TEST_FILE_BEGIN( TestRunUpgradeCatalog )

using namespace sw;

namespace
{
    constexpr const utf8* kRunCatalogXML = R"(<RunUpgradeCatalog>
        <Upgrade id="whip" type="Weapon" maxRank="2"><Stats damage="10"/><PerRank damage="3"/></Upgrade>
        <Upgrade id="heart" type="Passive"><Stats health="20"/></Upgrade>
        <Upgrade id="bloody_whip" type="Evolution" replaces="whip"><Require id="whip" rank="2"/><Require id="heart"/><Stats damage="30"/></Upgrade>
        <Upgrade id="gale" type="Boon" family="wind"><Stats speed="1"/></Upgrade>
        <Upgrade id="tide" type="Boon" family="sea"><Stats speed="1"/></Upgrade>
        <Upgrade id="storm" type="Boon"><Require id="gale"/><Require id="tide"/><Stats damage="5"/></Upgrade>
        <Upgrade id="calm" type="Boon" excludes="gale"><Stats health="5"/></Upgrade>
        <Upgrade id="hard" type="Condition" maxRank="3" heat="2"><Stats enemyHealth="0.5"/></Upgrade>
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
    // 이름 하나만 읽는 길은 받은 값에 같은 몫을 더한다(랭크마다 더하는 값 포함)
    float32 damage = 1.0f;
    build.addStat( catalog, hashed_string( "damage" ), damage );
    SW_EXPECT_EQUAL( 14.0f, damage );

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
    build.roll( catalog, RunBuild::makeMask( RunUpgradeType::Boon ), 8, random, listPick );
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
    float32 cursedHealth = 0.0f;
    build.addStat( catalog, hashed_string( "health" ), cursedHealth );
    SW_EXPECT_EQUAL( -10.0f, cursedHealth );

    build.clearRoom();
    build.clearRoom();
    SW_EXPECT_EQUAL( 0, RunBuildTestAccess::getCurseRooms( build, hashed_string( "chaos" ) ) );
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
    SW_EXPECT_EQUAL( 1, RunBuildTestAccess::countTag( build, catalog, hashed_string( "iron" ) ) );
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
    float32 speedSum = 0.0f;
    build.addStat( catalog, speed, speedSum );
    SW_EXPECT_EQUAL( 6.0f, speedSum ); // 태그 단계의 몫도 든다

    static constexpr const utf8* kArrNoArmor[] = { "speed" };
    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    SW_EXPECT_FALSE( catalog.validateStatNames( kArrNoArmor ) );
}

/** @brief [RunUpgradeCatalogTest] 덧수(`tagBonus`)는 고른 선택지가 그 태그의 개수에 더 보태는 수다. `tags` 에 없는 태그에도 보태고, 덧수까지 모아야 닿는 단계도 읽힌다 */
SW_TEST_CASE( RunUpgradeCatalogTest, TagBonusAddsToTheTagCount )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog>
        <TagSet tag="iron"><Bonus count="2"><Stats armor="1"/></Bonus><Bonus count="4"><Stats armor="5"/></Bonus></TagSet>
        <Upgrade id="plate" tags="iron"><TagBonus id="iron"/></Upgrade>
        <Upgrade id="emblem"><TagBonus id="iron" rank="2"/></Upgrade>
    </RunUpgradeCatalog>)",
                                                   "RunUpgradeCatalogTest" ) );
    const hashed_string iron( "iron" );
    RunBuild            build;
    SW_EXPECT_EQUAL( 0, RunBuildTestAccess::countTag( build, catalog, iron ) );
    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "emblem" ) ) );
    SW_EXPECT_EQUAL( 2, RunBuildTestAccess::countTag( build, catalog, iron ) );
    SW_EXPECT_EQUAL( 1, build.countTagBonuses( catalog ) );
    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "plate" ) ) );
    SW_EXPECT_EQUAL( 4, RunBuildTestAccess::countTag( build, catalog, iron ) );
    StatBlock stats;
    build.computeStats( catalog, stats );
    SW_EXPECT_EQUAL( 6.0f, stats.getValue( hashed_string( "armor" ) ) );
}

/** @brief [RunUpgradeCatalogTest] 영구 강화의 id 를 선행에 적은 선택지는 영구 강화의 벌을 넘겨야, 그 랭크를 채워야 나오고 고를 수 있다 */
SW_TEST_CASE( RunUpgradeCatalogTest, PermanentUpgradeGatesAChoice )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog>
        <Upgrade id="forge" type="Permanent" price="1" maxRank="2"/>
        <Upgrade id="temper" type="Boon"><Require id="forge" rank="2"/></Upgrade>
        <Upgrade id="plain" type="Boon"/>
    </RunUpgradeCatalog>)",
                                                   "RunUpgradeCatalogTest" ) );
    const hashed_string   boon( "temper" );
    const uint32          boonMask = RunBuild::makeMask( RunUpgradeType::Boon );
    RunBuild              permanent;
    RunBuild              build;
    DeterministicRandom32 random( 3 );
    vector<hashed_string> listPick;
    int32                 gold = 2;

    SW_REQUIRE_TRUE( permanent.buy( catalog, hashed_string( "forge" ), gold ) );
    SW_EXPECT_FALSE( build.take( catalog, boon, &permanent ) ); // 랭크 1 로는 모자라다
    build.roll( catalog, boonMask, 8, random, listPick, &permanent );
    SW_EXPECT_EQUAL( size_t{ 1 }, listPick.size() );

    SW_REQUIRE_TRUE( permanent.buy( catalog, hashed_string( "forge" ), gold ) );
    build.roll( catalog, boonMask, 8, random, listPick );
    SW_EXPECT_EQUAL( size_t{ 1 }, listPick.size() ); // 영구 강화의 벌을 넘기지 않으면 나오지 않는다
    SW_EXPECT_FALSE( build.take( catalog, boon ) );
    build.roll( catalog, boonMask, 8, random, listPick, &permanent );
    SW_EXPECT_EQUAL( size_t{ 2 }, listPick.size() );
    SW_EXPECT_TRUE( build.take( catalog, boon, &permanent ) );
}

/** @brief [RunUpgradeCatalogTest] 가진 태그의 선택지는 가중치에 `heldWeight` 를 곱한다 — 0 이면 그 태그를 하나 가진 뒤로 같은 태그가 나오지 않고, 가지기 전에는 그대로 나온다 */
SW_TEST_CASE( RunUpgradeCatalogTest, HeldTagScalesTheRollWeight )
{
    RunUpgradeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RunUpgradeCatalog>
        <TagSet tag="iron" heldWeight="0"><Bonus count="1"><Stats armor="1"/></Bonus></TagSet>
        <TagSet tag="light" heldWeight="4"><Bonus count="1"><Stats speed="1"/></Bonus></TagSet>
        <Upgrade id="plate" tags="iron"/>
        <Upgrade id="helm" tags="iron"/>
        <Upgrade id="visor" tags="iron,light"/>
        <Upgrade id="feather" tags="light"/>
    </RunUpgradeCatalog>)",
                                                   "RunUpgradeCatalogTest" ) );
    const uint32          boonMask = RunBuild::makeMask( RunUpgradeType::Boon );
    RunBuild              build;
    DeterministicRandom32 random( 5 );
    vector<hashed_string> listPick;
    build.roll( catalog, boonMask, 8, random, listPick );
    SW_EXPECT_EQUAL( size_t{ 4 }, listPick.size() );

    SW_REQUIRE_TRUE( build.take( catalog, hashed_string( "plate" ) ) );
    build.roll( catalog, boonMask, 8, random, listPick );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPick.size() ); // helm · visor 는 가중치 0 이다
    SW_EXPECT_EQUAL( hashed_string( "feather" ), listPick[0] );

    // 곱한 배율은 뽑는 무게일 뿐이라 0 이 아니면 후보에서 빠지지 않는다
    RunBuild lightBuild;
    SW_REQUIRE_TRUE( lightBuild.take( catalog, hashed_string( "feather" ) ) );
    lightBuild.roll( catalog, boonMask, 8, random, listPick );
    SW_EXPECT_EQUAL( size_t{ 3 }, listPick.size() );
}

/** @brief [RunUpgradeCatalogTest] 영영 걸리지 않거나 뜻이 겹치는 태그 데이터는 읽기 오류다 */
SW_TEST_CASE( RunUpgradeCatalogTest, BrokenTagSetsAreRejected )
{
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagUnknown" );
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagBonusTier" ); // 선택지보다 많은 개수 · 같은 개수 둘
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagSetShape" );  // 같은 태그의 <TagSet> 둘
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagBonusEmpty" );
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagAcrossRuns" );
    SW_EXPECT_LOG( "RunUpgradeCatalog.TagBonusRepeated" );
    for ( const utf8* pText : { R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a"><TagBonus id="iron"/></Upgrade></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a"><TagBonus id="iron"/><TagBonus id="iron" rank="2"/></Upgrade><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" type="Permanent"><TagBonus id="iron"/></Upgrade><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="2"><Stats armor="1"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus><Bonus count="1"><Stats armor="2"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus></TagSet><TagSet tag="iron"><Bonus count="1"><Stats armor="2"/></Bonus></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" tags="iron"/><TagSet tag="iron"><Bonus count="1"/></TagSet></RunUpgradeCatalog>)",
                                R"(<RunUpgradeCatalog><Upgrade id="a" type="Permanent" tags="iron"/><TagSet tag="iron"><Bonus count="1"><Stats armor="1"/></Bonus></TagSet></RunUpgradeCatalog>)" } )
    {
        RunUpgradeCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( pText, "RunUpgradeCatalogTest" ) );
    }
}

SW_TEST_FILE_END()
