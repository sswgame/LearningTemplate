#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Combat/SquadBurst.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemOptionDef.h"
#include "Game/Framework/Runtime/Gameplay/Progression/GachaState.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/JobTree.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/PassiveLoadout.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/StoryRoster.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Character/Combat/Damage/ElementChartTestAccess.h"

SW_TEST_FILE_BEGIN( TestRPGProgressionRules )

SW_TEST_CASE( LiveProgressTest, ResetsByDayAndWeekAndRejectsClockRollback )
{
    sw::PeriodicProgressRules rules;
    rules._listAllowance.push_back( sw::AllowanceDef{ "Fatigue", 1, sw::ResetPeriod::Daily, 0 } );
    rules._listAllowance.push_back( sw::AllowanceDef{ "Dungeon", 1, sw::ResetPeriod::Weekly, 0 } );
    rules._listMission.push_back( sw::MissionDef{ "Kill", "kill", "Slayer", 2, sw::ResetPeriod::Once } );

    sw::PeriodicProgress progress;
    progress.advanceDay( rules, 7 );
    SW_EXPECT_TRUE( progress.trySpend( rules, "Fatigue", 1 ) );
    SW_EXPECT_TRUE( progress.trySpend( rules, "Dungeon", 1 ) );
    SW_EXPECT_FALSE( progress.trySpend( rules, "Fatigue", 1 ) );
    progress.advanceDay( rules, 6 ); // 되돌린 시계
    SW_EXPECT_FALSE( progress.trySpend( rules, "Fatigue", 1 ) );
    progress.advanceDay( rules, 8 );
    SW_EXPECT_EQUAL( 1, progress.getRemaining( rules, "Fatigue" ) );
    SW_EXPECT_EQUAL( 0, progress.getRemaining( rules, "Dungeon" ) );
    progress.advanceDay( rules, 11 ); // 다음 월요일
    SW_EXPECT_EQUAL( 1, progress.getRemaining( rules, "Dungeon" ) );

    SW_EXPECT_FALSE( progress.tryClaim( rules, "Kill" ) );
    progress.addStat( rules, "kill", 9 );
    SW_EXPECT_TRUE( progress.tryClaim( rules, "Kill" ) );
    SW_EXPECT_FALSE( progress.tryClaim( rules, "Kill" ) );
    SW_EXPECT_TRUE( progress.hasTitle( "Slayer" ) );
}

SW_TEST_CASE( LiveProgressTest, UnusedAllowanceRestsUpToTheCap )
{
    sw::PeriodicProgressRules rules;
    rules._listAllowance.push_back( sw::AllowanceDef{ "Fatigue", 100, sw::ResetPeriod::Daily, 150 } );
    sw::PeriodicProgress progress;
    progress.advanceDay( rules, 10 );
    SW_EXPECT_EQUAL( 100, progress.getRemaining( rules, "Fatigue" ) ); // 처음 연 날은 이월이 없다
    SW_REQUIRE_TRUE( progress.trySpend( rules, "Fatigue", 70 ) );
    progress.advanceDay( rules, 11 );
    SW_EXPECT_EQUAL( 130, progress.getRemaining( rules, "Fatigue" ) ); // 오늘 100 + 남긴 30
    progress.advanceDay( rules, 11 );
    SW_EXPECT_EQUAL( 130, progress.getRemaining( rules, "Fatigue" ) ); // 같은 날은 다시 쌓지 않는다
    progress.advanceDay( rules, 14 );
    SW_EXPECT_EQUAL( 250, progress.getRemaining( rules, "Fatigue" ) ); // 남긴 130 + 건너뛴 이틀, 상한 150

    rules._listAllowance[0]._restCap = 40; // 패치로 상한이 줄었다
    SW_EXPECT_EQUAL( 140, progress.getRemaining( rules, "Fatigue" ) );
}

SW_TEST_CASE( LiveProgressTest, IdleRewardStampsFirstThenPaysUpToTheCap )
{
    sw::PeriodicProgressRules rules;
    rules._idlePerHour  = 20;
    rules._idleCapHours = 8;
    sw::PeriodicProgress progress;
    SW_EXPECT_EQUAL( 0, progress.claimIdle( rules, 1000 ) );
    SW_EXPECT_EQUAL( 60, progress.claimIdle( rules, 1000 + 3 * sw::constant::time::kSecondsPerHour ) );
    SW_EXPECT_EQUAL( 160, progress.claimIdle( rules, 1000 + 100 * sw::constant::time::kSecondsPerHour ) );
    SW_EXPECT_EQUAL( 0, progress.claimIdle( rules, 1000 ) ); // 시계를 되돌려도 받지 않는다
}

SW_TEST_CASE( JobTreeTest, OpensOnRequiredLevelAndKeepsMainAndSubApart )
{
    sw::JobTreeRules rules;
    rules._listJob.push_back( sw::JobDef{ "Squire", {} } );
    rules._listJob.push_back( sw::JobDef{ "Knight", { sw::JobRequirement{ "Squire", 3 } } } );
    sw::JobTree job;
    SW_EXPECT_TRUE( job.setMainJob( rules, "Squire" ) );
    SW_EXPECT_FALSE( job.setMainJob( rules, "Knight" ) );
    SW_EXPECT_FALSE( job.setSecondaryJob( rules, "Squire" ) );
    job.addLevel( 2 );
    SW_EXPECT_TRUE( job.setMainJob( rules, "Knight" ) );
    SW_EXPECT_TRUE( job.setSecondaryJob( rules, "Squire" ) );
}

SW_TEST_CASE( PassiveLoadoutTest, LearnsAfterBattlesAndRespectsBudget )
{
    sw::PassiveRules rules;
    rules._budget = 3;
    rules._listPassive.push_back( sw::PassiveDef{ "A", 2, 1 } );
    rules._listPassive.push_back( sw::PassiveDef{ "B", 2, 2 } );
    sw::PassiveLoadout loadout;
    loadout.finishBattle( rules, { "A", "B" } );
    SW_EXPECT_FALSE( loadout.equip( rules, "B" ) );
    SW_EXPECT_TRUE( loadout.equip( rules, "A" ) );
    loadout.finishBattle( rules, { "B" } );
    SW_EXPECT_FALSE( loadout.equip( rules, "B" ) ); // 상한 3 에 2 + 2
    loadout.unequip( "A" );
    SW_EXPECT_TRUE( loadout.equip( rules, "B" ) );
}

SW_TEST_CASE( DrawHistoryTest, PityGuaranteesTopAndRerollKeepsLockedLines )
{
    sw::DrawBannerDef banner;
    banner._pityCount = 3;
    banner._listEntry.push_back( sw::DrawEntryDef{ "Common", 1000000, false } );
    banner._listEntry.push_back( sw::DrawEntryDef{ "Star", 1, true } );
    sw::GachaState history;
    history.setSeed( 7 );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_TRUE( history.draw( banner ).has_value() );
    }
    SW_EXPECT_EQUAL( 1, history.getOwnedCount( "Star" ) );
    SW_EXPECT_EQUAL( 1, history.getLimitBreakLevel( banner, "Common" ) );

    const sw::vector<sw::ItemOptionDef> listDef{
        sw::ItemOptionDef{"Attack", 3, 1, 9},
        sw::ItemOptionDef{ "Speed", 1, 1, 9}
    };
    SW_EXPECT_NEAR( 0.75f, sw::ItemOptionDef::computeChance( listDef, "Attack" ), 1.0e-6f );
    sw::DeterministicRandom32 random;
    random.setSeed( 3 );
    sw::vector<sw::RolledOption> listRoll;
    sw::ItemOptionDef::reroll( listDef, 2, 0, random, listRoll );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listRoll.size() );
    if ( listRoll.size() != 2 )
        return;
    SW_EXPECT_TRUE( listRoll[0]._id != listRoll[1]._id );
    const sw::RolledOption locked = listRoll[0];
    sw::ItemOptionDef::reroll( listDef, 2, 1, random, listRoll );
    SW_EXPECT_TRUE( listRoll[0]._id == locked._id && listRoll[0]._value == locked._value );
}

SW_TEST_CASE( StoryRosterTest, KeepsProgressPerCharacterAndPlaysChatOnce )
{
    sw::StoryRules rules;
    rules._listCharacter.push_back( sw::StoryCharacterDef{ "Ari", { "ari_1" } } );
    rules._listCharacter.push_back( sw::StoryCharacterDef{ "Bom", { "bom_1" } } );
    rules._listChat.push_back( sw::PartyChatDef{
        "meet",
        { "Ari", "Bom" },
        { "ari_1" }
    } );
    sw::StoryRoster roster;
    SW_EXPECT_FALSE( roster.playPartyChat( rules, { "Ari", "Bom" } ).has_value() );
    SW_EXPECT_TRUE( roster.switchTo( rules, "Ari" ) );
    SW_EXPECT_TRUE( roster.completeChapter( rules ).has_value() );
    SW_EXPECT_FALSE( roster.completeChapter( rules ).has_value() );
    SW_EXPECT_EQUAL( 0, roster.getCompletedCount( "Bom" ) );
    SW_EXPECT_TRUE( roster.playPartyChat( rules, { "Ari", "Bom" } ).has_value() );
    SW_EXPECT_FALSE( roster.playPartyChat( rules, { "Ari", "Bom" } ).has_value() );
}

SW_TEST_CASE( SquadBurstTest, ChainsInOrderAndSyncsLevels )
{
    sw::SquadBurst     burst;
    const sw::Duration duration = sw::Duration::fromSeconds( 1 );
    SW_EXPECT_FALSE( burst.tryBurst( 2, duration ) );
    SW_EXPECT_TRUE( burst.tryBurst( 1, duration ) );
    SW_EXPECT_TRUE( burst.tryBurst( 2, duration ) );
    SW_EXPECT_TRUE( burst.tryBurst( 3, duration ) );
    SW_EXPECT_TRUE( burst.isFullBurst() );
    burst.update( sw::GameSeconds{ 2.0f } );
    SW_EXPECT_FALSE( burst.isFullBurst() );
    SW_EXPECT_EQUAL( 0, burst.getStage() );
    SW_EXPECT_EQUAL( 50, sw::SquadBurst::computeSyncedLevel( { 80, 60, 50, 1 }, 1, 3 ) );
    SW_EXPECT_NEAR( 1.05f, sw::SquadBurst::computeFormationBonus( { "a", "a", "a", "b" } ), 1.0e-6f );
}

SW_TEST_CASE( ElementReactionTest, ConsumesAuraOnReaction )
{
    sw::ElementChart chart;
    sw::ElementChartTestAccess::addReaction( chart, sw::ElementReactionParams{ "Water", "Fire", "Vaporize", "", 1.5f } );
    sw::hashed_string aura;
    SW_EXPECT_TRUE( chart.applyElement( aura, "Water" )._reaction.empty() );
    SW_EXPECT_TRUE( chart.applyElement( aura, "Fire" )._reaction == sw::hashed_string( "Vaporize" ) );
    SW_EXPECT_TRUE( aura.empty() );
}

SW_TEST_FILE_END()
