#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEvolutionRules )

/**
 * @brief [EvolutionRulesTest] 조건은 모두 맞아야 하고 계기(성장 · 아이템 · 교환)는 서로 섞이지 않는다
 */
SW_TEST_CASE( EvolutionRulesTest, TriggersAndConditions )
{
    sw::EvolutionDef grown{};
    grown._level      = 10;
    grown._friendship = 100;
    grown._timeOfDay  = sw::hashed_string( "Night" );
    grown._place      = sw::hashed_string( "glade" );

    sw::EvolutionContext context{};
    context._level      = 10;
    context._friendship = 100;
    context._timeOfDay  = sw::hashed_string( "Night" );
    context._place      = sw::hashed_string( "glade" );
    SW_EXPECT_TRUE( grown.isMet( context ) );

    context._level = 9;
    SW_EXPECT_FALSE( grown.isMet( context ) );
    context._level     = 10;
    context._timeOfDay = sw::hashed_string( "Day" );
    SW_EXPECT_FALSE( grown.isMet( context ) );
    context._timeOfDay = sw::hashed_string( "Night" );
    context._place     = sw::hashed_string( "cave" );
    SW_EXPECT_FALSE( grown.isMet( context ) );
    context._place  = sw::hashed_string( "glade" );
    context._bTrade = true; // 교환 직후에는 성장 분기가 아니다
    SW_EXPECT_FALSE( grown.isMet( context ) );

    sw::EvolutionDef tradeOnly{};
    tradeOnly._bTrade = true;
    SW_EXPECT_TRUE( tradeOnly.isMet( context ) );
    SW_EXPECT_FALSE( tradeOnly.isMet( sw::EvolutionContext{} ) );
}

/** @brief [EvolutionRulesTest] 가방에서 고르는 분기는 아이템 · 재료가 있어야 맞고, 확인은 그것을 빼며 되돌릴 수 있는 분기만 앞 형태를 남긴다 */
SW_TEST_CASE( EvolutionRulesTest, BagChoiceConsumesAndReverts )
{
    sw::ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ItemCatalog><Item id="core" maxStack="10"/><Item id="shard" maxStack="10"/></ItemCatalog>)", "EvolutionRulesTest" ) );
    sw::Inventory bag( catalog, 4 );

    sw::vector<sw::EvolutionDef> listEvolution( 2 );
    listEvolution[0]._targetID      = sw::hashed_string( "flame" );
    listEvolution[0]._itemID        = sw::CatalogKey<sw::ItemDef>( sw::hashed_string( "core" ) );
    listEvolution[0]._materialID    = sw::CatalogKey<sw::ItemDef>( sw::hashed_string( "shard" ) );
    listEvolution[0]._materialCount = 2;
    listEvolution[0]._bRevertible   = true;
    listEvolution[1]._targetID      = sw::hashed_string( "stone" );
    listEvolution[1]._level         = 5;

    sw::EvolutionContext context{};
    context._level = 5;
    sw::vector<sw::hashed_string> listTarget;
    sw::EvolutionDef::collectMet( listEvolution, context, &bag, listTarget );
    SW_REQUIRE_EQUAL( 1u, listTarget.size() );
    SW_EXPECT_TRUE( listTarget[0] == sw::hashed_string( "stone" ) );

    SW_EXPECT_EQUAL( 1, bag.addItem( sw::hashed_string( "core" ), 1 ) );
    SW_EXPECT_EQUAL( 2, bag.addItem( sw::hashed_string( "shard" ), 2 ) );
    sw::EvolutionDef::collectMet( listEvolution, context, &bag, listTarget );
    SW_EXPECT_EQUAL( 2u, listTarget.size() );

    const sw::EvolutionDef* const pChosen = sw::EvolutionDef::findChoice( listEvolution, context, sw::hashed_string( "flame" ), &bag );
    SW_REQUIRE_NOT_NULL( pChosen );
    sw::EvolutionRecord record{};
    SW_EXPECT_TRUE( record.commit( *pChosen, sw::hashed_string( "ember" ), &bag, true ) );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( sw::hashed_string( "core" ) ) );
    SW_EXPECT_EQUAL( 0, bag.getItemCount( sw::hashed_string( "shard" ) ) );
    SW_EXPECT_FALSE( record.commit( *pChosen, sw::hashed_string( "flame" ), &bag, true ) ); // 재료가 없다
    SW_EXPECT_TRUE( record.canRevert() );
    SW_EXPECT_TRUE( record.revert().value() == sw::hashed_string( "ember" ) );
    SW_EXPECT_FALSE( record.revert().has_value() );
}

/** @brief [EvolutionRulesTest] 분기가 하나면 연출 뒤에 대상이 나오고, 여럿이면 고를 때까지 기다리며 취소하면 비운다 */
SW_TEST_CASE( EvolutionRulesTest, PendingWaitsForChoiceOrShowTime )
{
    sw::vector<sw::EvolutionDef> listEvolution( 1 );
    listEvolution[0]._targetID = sw::hashed_string( "a" );
    sw::PendingEvolution pending{};
    SW_REQUIRE_TRUE( pending.start( listEvolution, sw::EvolutionContext{}, nullptr ) );
    SW_EXPECT_FALSE( pending.advance( 0.5f, sw::Duration::fromSeconds( 1 ) ).has_value() );
    SW_EXPECT_TRUE( pending.advance( 0.5f, sw::Duration::fromSeconds( 1 ) ).value() == sw::hashed_string( "a" ) );

    listEvolution.resize( 2 );
    listEvolution[1]._targetID = sw::hashed_string( "b" );
    SW_REQUIRE_TRUE( pending.start( listEvolution, sw::EvolutionContext{}, nullptr ) );
    SW_EXPECT_FALSE( pending.advance( 10.0f, sw::Duration::fromSeconds( 1 ) ).has_value() );
    pending.cancel();
    SW_EXPECT_FALSE( pending.isActive() );
}

/** @brief [EvolutionRulesTest] 물리친 레벨까지는 자동 진화를 묻지 않고, 성장이 없는 대상(0)도 물리치면 막힌다 */
SW_TEST_CASE( EvolutionRulesTest, DeclinedLevelBlocksUntilGrown )
{
    sw::EvolutionRecord record{};
    SW_EXPECT_FALSE( record.isDeclined( 0 ) );
    record.decline( 5 );
    SW_EXPECT_TRUE( record.isDeclined( 5 ) );
    SW_EXPECT_FALSE( record.isDeclined( 6 ) );
    record.decline( 0 );
    SW_EXPECT_TRUE( record.isDeclined( 0 ) );
}

SW_TEST_FILE_END()
