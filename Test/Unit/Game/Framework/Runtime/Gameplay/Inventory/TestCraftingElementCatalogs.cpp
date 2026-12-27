// CraftingElementCatalogsTest — 제작 레시피(RecipeDef · ItemStackParams)와 속성 상성표(ElementRuleParams · ElementStatusChance)의 칸 읽기.
#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCraftingElementCatalogs )

using namespace sw;

/** @brief [CraftingElementCatalogsTest] 레시피 — 칸 이름(`level` · `known`), 물건 줄의 `count` 기본 1. 0 개 줄이 있는 레시피는 오류이고 파일째 읽지 않는다 */
SW_TEST_CASE( CraftingElementCatalogsTest, RecipeReadsPropertiesAndItemLines )
{
    RecipeCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="Sword" station="Anvil" time="3" level="2" known="false"><In item="Iron" count="2"/><Tool item="Hammer"/><Out item="Sword"/></Recipe>
    </RecipeCatalog>)",
                                                   "recipes" ) );
    const RecipeDef* pSword = catalog.find( hashed_string( "Sword" ) );
    SW_REQUIRE_NOT_NULL( pSword );
    SW_EXPECT_EQUAL( 2, pSword->_requiredLevel );
    SW_EXPECT_FALSE( pSword->_bStartsKnown );
    SW_EXPECT_TRUE( pSword->_inputs.hasItem( hashed_string( "Iron" ) ) );
    SW_EXPECT_TRUE( pSword->_tools.hasItem( hashed_string( "Hammer" ) ) );

    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Crafting.RecipeInvalidFieldsSkipped" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<RecipeCatalog>
        <Recipe id="Bad"><In item="Iron" count="0"/></Recipe>
    </RecipeCatalog>)",
                                                   "recipes" ) );
    SW_EXPECT_TRUE( catalog.find( hashed_string( "Sword" ) ) != nullptr ); // 실패한 읽기는 앞 값을 그대로 둔다
}

/** @brief [CraftingElementCatalogsTest] 상성표 — 규칙 배율과 상태 확률을 읽는다. 확률 1 초과 상태가 있으면 파일째 읽지 않는다 */
SW_TEST_CASE( CraftingElementCatalogsTest, ElementChartReadsRulesAndStatus )
{
    ElementChart chart;
    SW_REQUIRE_TRUE( chart.loadFromDetachedText( R"(<ElementChart>
        <Element id="Fire"/><Element id="Ice"/>
        <Rule attack="Fire" defend="Ice" multiplier="2"/>
        <Status element="Fire" status="Burn" chance="0.25"/>
    </ElementChart>)",
                                                 "elements" ) );
    SW_EXPECT_NEAR( 2.0f, chart.getMultiplier( hashed_string( "Fire" ), hashed_string( "Ice" ) ), 1e-6f );
    SW_REQUIRE_EQUAL( size_t( 1 ), chart.getStatusChances().size() );
    SW_EXPECT_NEAR( 0.25f, chart.getStatusChances()[0]._chance, 1e-6f );

    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "ElementChart.StatusInvalidSkipped" );
    SW_EXPECT_FALSE( chart.loadFromDetachedText( R"(<ElementChart>
        <Element id="Ice"/>
        <Status element="Ice" status="Freeze" chance="1.5"/>
    </ElementChart>)",
                                                 "elements" ) );
}

SW_TEST_FILE_END()
