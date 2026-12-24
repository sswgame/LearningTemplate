#include "pch.h"

#include "Core/Container/string.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidProgress.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBossRaidProgress )

using namespace sw;

namespace
{
    constexpr int64 kWeek = 7 * 24 * 60 * 60;

    constexpr const utf8* kRaidXML = R"(<BossRaidCatalog startItemLevel="100" weekResetOffset="0">
        <Gate id="a" requiredItemLevel="100" itemLevelReward="10" weeklyGold="1000">
            <Health maxHealth="10"/><Strike/><Pattern id="p" aim="Front" shape="Circle" radius="1" windup="1"/>
        </Gate>
        <Gate id="b" requiredItemLevel="110" itemLevelReward="10" weeklyGold="1500">
            <Health maxHealth="10"/><Strike/><Pattern id="p" aim="Front" shape="Circle" radius="1" windup="1"/>
        </Gate>
        <Class id="c" tripodTree="t"><Skill id="s"/></Class>
    </BossRaidCatalog>)";
} // namespace

SW_TEST_CASE( BossRaidProgressTest, WeeklyRewardOnceAndGatesOpenInOrder )
{
    BossRaidCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRaidXML, "BossRaidTest" ) );
    BossRaidProgress progress;
    progress.reset( catalog );
    progress.advanceTo( catalog, kWeek * 10 );

    SW_EXPECT_TRUE( progress.getEntry( catalog, 1 ) == BossRaidEntry::ItemLevelTooLow );
    SW_EXPECT_TRUE( progress.settleClear( catalog, 0 ) );
    SW_EXPECT_FALSE( progress.settleClear( catalog, 0 ) );
    SW_EXPECT_EQUAL( 1000, progress.getGold() );
    SW_EXPECT_EQUAL( 110, progress.getItemLevel() );
    SW_EXPECT_TRUE( progress.getEntry( catalog, 1 ) == BossRaidEntry::Open );

    // 다음 주에는 앞 관문부터 다시 깨고 보상도 다시 받는다
    progress.advanceTo( catalog, kWeek * 11 );
    SW_EXPECT_TRUE( progress.getEntry( catalog, 1 ) == BossRaidEntry::PreviousGateNotCleared );
    SW_EXPECT_TRUE( progress.settleClear( catalog, 0 ) );
    SW_EXPECT_EQUAL( 2000, progress.getGold() );
}

SW_TEST_CASE( BossRaidProgressTest, SavedTextRoundTripsAndRefusesGarbage )
{
    BossRaidCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kRaidXML, "BossRaidTest" ) );
    BossRaidProgress progress;
    progress.reset( catalog );
    progress.advanceTo( catalog, kWeek * 10 );
    SW_REQUIRE_TRUE( progress.settleClear( catalog, 0 ) );

    BossRaidProgress loaded;
    SW_REQUIRE_TRUE( loaded.fromText( progress.toText() ) );
    SW_EXPECT_EQUAL( 1000, loaded.getGold() );
    SW_EXPECT_TRUE( loaded.isCleared( 0 ) );
    SW_EXPECT_FALSE( loaded.fromText( "gold=abc" ) );
    SW_EXPECT_EQUAL( 1000, loaded.getGold() );
}

SW_TEST_FILE_END()
