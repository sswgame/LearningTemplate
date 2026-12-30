#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AreaSurvival/AreaSurvivalMatch.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestAreaSurvivalMatch )

/** @brief 지역 둘 · 야생 하나 · 장비 하나가 있는 작은 데이터입니다. */
struct SmallSurvivalData
{
    sw::AreaSurvivalCatalog _catalog{};
    sw::RecipeCatalog       _recipes{};
    sw::LootCatalog         _loot{};

    bool load()
    {
        const sw::string_view catalog =
            "<AreaSurvivalCatalog teamCount=\"2\" teamSize=\"1\">"
            "<Area id=\"a\" x=\"10\" y=\"10\" lootTable=\"crate\" gatherItem=\"salvage_scrap\"/><Area id=\"b\" x=\"60\" y=\"10\" lootTable=\"crate\" gatherItem=\"salvage_wood\"/>"
            "<Wild id=\"hound\" area=\"b\" lootTable=\"crate\"/>"
            "<Gear id=\"salvage_blade\" slot=\"Weapon\" weapon=\"Blade\" attack=\"18\"/>"
            "<Restrict id=\"a\" at=\"20\"/><Restrict id=\"b\" at=\"40\"/>"
            "</AreaSurvivalCatalog>";
        const sw::string_view recipes =
            "<RecipeCatalog><Recipe id=\"salvage_blade\" known=\"true\"><In item=\"salvage_scrap\" count=\"2\"/><Out item=\"salvage_blade\"/></Recipe></RecipeCatalog>";
        const sw::string_view loot     = "<LootCatalog><Table id=\"crate\" rolls=\"1\"><Entry item=\"salvage_scrap\" weight=\"1\"/></Table></LootCatalog>";
        const bool            bCatalog = _catalog.loadFromDetachedText( catalog );
        const bool            bRecipes = _recipes.loadFromDetachedText( recipes );
        return _loot.loadFromDetachedText( loot ) && bCatalog && bRecipes;
    }
};

/** @brief [AreaSurvivalTest] 재료 없는 제작 · 자기 공격은 거절하고 기록하지 않으며, 채집한 재료로 만든 무기는 장착할 수 있다 */
SW_TEST_CASE( AreaSurvivalTest, ValidatesCommands )
{
    SmallSurvivalData data;
    SW_EXPECT_TRUE( data.load() );
    sw::AreaSurvivalMatch match;
    SW_EXPECT_TRUE( match.initialize( data._catalog, data._recipes, data._loot, 3 ) );
    sw::SurvivalCommand craft;
    craft._type = sw::SurvivalCommandType::Craft;
    craft._id   = "salvage_blade";
    SW_EXPECT_FALSE( match.submit( craft ) );
    sw::SurvivalCommand attack;
    attack._type  = sw::SurvivalCommandType::Attack;
    attack._value = 0;
    SW_EXPECT_FALSE( match.submit( attack ) );
    SW_EXPECT_TRUE( match.getCommandLog().empty() );

    sw::SurvivalCommand bot;
    bot._type = sw::SurvivalCommandType::SetBot;
    SW_EXPECT_TRUE( match.submit( bot ) );
    sw::SurvivalCommand gather;
    gather._type = sw::SurvivalCommandType::Gather;
    SW_EXPECT_TRUE( match.submit( gather ) );
    SW_EXPECT_FALSE( match.submit( gather ) ); // 채집 간격
    for ( int32 step = 0; step < 40; ++step )
    {
        match.step();
    }
    SW_EXPECT_TRUE( match.submit( gather ) );
    SW_EXPECT_TRUE( match.submit( craft ) );
    sw::SurvivalCommand equip;
    equip._type = sw::SurvivalCommandType::Equip;
    equip._id   = "salvage_blade";
    SW_EXPECT_TRUE( match.submit( equip ) );
    SW_EXPECT_EQUAL( 30.0f, match.computeAttack( 0 ) );
}

/** @brief [AreaSurvivalTest] 봇끼리 흘린 판은 모든 구역이 닫히며 팀 순위로 끝나고, 명령 기록을 다시 흘리면 같은 상태가 된다(리플레이) */
SW_TEST_CASE( AreaSurvivalTest, BotsFinishAndReplayMatches )
{
    SmallSurvivalData data;
    SW_EXPECT_TRUE( data.load() );
    sw::AreaSurvivalMatch match;
    SW_EXPECT_TRUE( match.initialize( data._catalog, data._recipes, data._loot, 5 ) );
    sw::SurvivalCommand bot;
    bot._type  = sw::SurvivalCommandType::SetBot;
    bot._value = 1;
    SW_EXPECT_TRUE( match.submit( bot ) );
    for ( int32 step = 0; step < 3000 && match.isEnded() == false; ++step )
    {
        match.step();
    }
    SW_EXPECT_TRUE( match.isEnded() );
    SW_EXPECT_EQUAL( 3, match.getTeamRank( 0 ) + match.getTeamRank( 1 ) );

    sw::AreaSurvivalMatch replayed;
    SW_EXPECT_TRUE( replayed.replay( data._catalog, data._recipes, data._loot, 5, match.getCommandLog(), match.getStepCount() ) );
    SW_EXPECT_EQUAL( match.computeStateHash(), replayed.computeStateHash() );
}

/** @brief [AreaSurvivalTest] 다시 연 판은 명령 기록과 걸음이 비고 방금 연 판과 같은 상태다(넷 클라이언트가 서버의 기록만 받게 다시 연다) */
SW_TEST_CASE( AreaSurvivalTest, RestartReturnsToTheOpenedState )
{
    SmallSurvivalData data;
    SW_REQUIRE_TRUE( data.load() );
    sw::AreaSurvivalMatch match;
    SW_REQUIRE_TRUE( match.initialize( data._catalog, data._recipes, data._loot, 5 ) );
    const uint64        opened = match.computeStateHash();
    sw::SurvivalCommand bot;
    bot._type = sw::SurvivalCommandType::SetBot;
    SW_REQUIRE_TRUE( match.submit( bot ) );
    match.step();

    SW_REQUIRE_TRUE( match.restart() );
    SW_EXPECT_TRUE( match.getCommandLog().empty() );
    SW_EXPECT_EQUAL( 0u, match.getStepCount() );
    SW_EXPECT_EQUAL( 5u, match.getSeed() );
    SW_EXPECT_EQUAL( opened, match.computeStateHash() );
}

/** @brief [AreaSurvivalTest] 태그 재료를 쓰는 레시피 · 없는 전리품 표로는 판을 열지 않는다(재료 없이 만들어 주지 않는다) */
SW_TEST_CASE( AreaSurvivalTest, RefusesTagInputsAndUnknownLoot )
{
    SW_EXPECT_LOG( "AreaSurvival.TagInputUnsupported" );
    SW_EXPECT_LOG( "AreaSurvival.UnknownLoot" );
    (void)sw::test::TestRunner::declareTestTag( "Test.Salvage" );
    SmallSurvivalData data;
    SW_REQUIRE_TRUE( data.load() );
    sw::RecipeCatalog tagRecipes;
    SW_REQUIRE_TRUE( tagRecipes.loadFromDetachedText( "<RecipeCatalog><Recipe id=\"salvage_blade\"><InTag tag=\"Test.Salvage\"/><Out item=\"salvage_blade\"/></Recipe></RecipeCatalog>" ) );
    sw::AreaSurvivalMatch match;
    SW_EXPECT_FALSE( match.initialize( data._catalog, tagRecipes, data._loot, 3 ) );
    SW_EXPECT_FALSE( match.initialize( data._catalog, data._recipes, sw::LootCatalog{}, 3 ) );
    SW_EXPECT_TRUE( match.getSurvivors().empty() );
}

/** @brief [AreaSurvivalTest] 사냥한 야생은 재등장 시간 전에는 돌아오지 않고, 지나면 제 체력으로 다시 나타난다 */
SW_TEST_CASE( AreaSurvivalTest, HuntedWildlifeComesBackAfterItsDelay )
{
    SmallSurvivalData data;
    SW_REQUIRE_TRUE( data.load() );
    sw::AreaSurvivalCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( "<AreaSurvivalCatalog teamCount=\"2\" teamSize=\"1\" health=\"300\" attack=\"12\" range=\"2\" speed=\"6\" attackInterval=\"1\">"
                                                   "<Area id=\"a\" x=\"10\" y=\"10\" lootTable=\"crate\" gatherItem=\"salvage_scrap\"/><Area id=\"b\" x=\"60\" y=\"10\" lootTable=\"crate\" gatherItem=\"salvage_wood\"/>"
                                                   "<Wild id=\"hound\" area=\"b\" health=\"90\" attack=\"10\" range=\"2\" attackInterval=\"1.2\" respawn=\"5\" lootTable=\"crate\"/>"
                                                   "<Restrict id=\"a\" at=\"200\"/><Restrict id=\"b\" at=\"200\"/>"
                                                   "</AreaSurvivalCatalog>" ) );
    sw::AreaSurvivalMatch match;
    SW_REQUIRE_TRUE( match.initialize( catalog, data._recipes, data._loot, 3 ) );
    sw::SurvivalCommand command;
    command._type = sw::SurvivalCommandType::SetBot;
    for ( int32 survivor = 0; survivor < 2; ++survivor )
    {
        command._survivor = survivor;
        SW_REQUIRE_TRUE( match.submit( command ) );
    }
    SW_REQUIRE_TRUE( match.placeSurvivor( 0, sw::float2{ 60.0f, 10.0f } ) );
    command       = sw::SurvivalCommand{};
    command._type = sw::SurvivalCommandType::Hunt;
    SW_REQUIRE_TRUE( match.submit( command ) );
    for ( int32 step = 0; step < 200 && match.getWildlife()[0].isAlive(); ++step )
    {
        match.step();
    }
    SW_REQUIRE_FALSE( match.getWildlife()[0].isAlive() );
    for ( int32 step = 0; step < 40; ++step ) // 4 초
    {
        match.step();
    }
    SW_EXPECT_FALSE( match.getWildlife()[0].isAlive() );
    for ( int32 step = 0; step < 20; ++step ) // 6 초
    {
        match.step();
    }
    SW_EXPECT_EQUAL( 90.0f, match.getWildlife()[0]._health );
    SW_EXPECT_FALSE( match.isEnded() );
}

SW_TEST_FILE_END()
