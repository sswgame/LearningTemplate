#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Arcana/ArcanaComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"

SW_TEST_FILE_BEGIN( TestArcana )

using namespace sw;

namespace
{
    /** @struct ArcanaComponentTestAccess @brief `ArcanaComponent` 의 비공개 값을 테스트에 엽니다. */
    struct ArcanaComponentTestAccess
    {
        static constexpr const utf8* kRevealedField = "_listRevealed";

        static float32 getRevealedCount( const ArcanaComponent& self ) { return static_cast<float32>( test::ReflectedFieldRead::readReference<vector<ArcanaReveal>>( self, kRevealedField ).size() ); }
    };

    constexpr const utf8* kCatalogXML = R"(<ItemCatalog>
  <Item id="moonbell" category="Material" maxStack="20"/>
  <Item id="snowroot" category="Material" maxStack="20"/>
  <Item id="potion" category="Food" maxStack="20"/>
  <Item id="gem" category="Material" maxStack="20"/>
  <Item id="amulet" category="Armor" slot="Neck"/>
  <Item id="sword" category="Weapon" slot="Weapon"/>
</ItemCatalog>)";

    ArcanaIngredient makeIngredient( const utf8* pItem, const utf8* pOwnEffect )
    {
        ArcanaIngredient ingredient;
        ingredient._item = hashed_string( pItem );
        ingredient._listEffect.push_back( hashed_string( pOwnEffect ) );
        ingredient._listEffect.push_back( hashed_string( "vigor" ) );
        return ingredient;
    }

    void fillArcana( ArcanaComponent& arcana )
    {
        arcana.addIngredient( makeIngredient( "moonbell", "frost" ) );
        arcana.addIngredient( makeIngredient( "snowroot", "calm" ) );
        ArcanaPotion potion;
        potion._effect = hashed_string( "vigor" );
        potion._item   = hashed_string( "potion" );
        arcana.addPotion( potion );
        ArcanaEnchantment enchantment;
        enchantment._id         = hashed_string( "might" );
        enchantment._sourceItem = CatalogKey<ItemDef>{ hashed_string( "amulet" ) };
        enchantment._statID     = hashed_string( "attack" );
        enchantment._value      = 4;
        arcana.addEnchantment( enchantment );
        ArcanaSoulGem gem;
        gem._item  = hashed_string( "gem" );
        gem._scale = 2.0f;
        arcana.addSoulGem( gem );
    }
} // namespace

SW_TEST_CASE( ArcanaTest, BrewSpendsIngredientsAndRevealsSharedEffect )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCatalogXML, "ArcanaTest" ) );
    GameObjectManager manager;
    ArcanaComponent*  pArcana = manager.createGameObject( hashed_string( "Mage" ) )->addComponent<ArcanaComponent>();
    fillArcana( *pArcana );
    Inventory bag{ catalog, 8 };
    SW_EXPECT_FALSE( pArcana->brew( bag, hashed_string( "moonbell" ), hashed_string( "snowroot" ) ) );
    (void)bag.addItem( hashed_string( "moonbell" ), 2 );
    (void)bag.addItem( hashed_string( "snowroot" ), 1 );
    SW_EXPECT_TRUE( pArcana->brew( bag, hashed_string( "moonbell" ), hashed_string( "snowroot" ) ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "potion" ) ), 1 );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "moonbell" ) ), 1 );
    SW_EXPECT_EQUAL( ArcanaComponentTestAccess::getRevealedCount( *pArcana ), 2.0f );
    SW_EXPECT_TRUE( pArcana->taste( bag, hashed_string( "moonbell" ) ) );
    SW_EXPECT_EQUAL( ArcanaComponentTestAccess::getRevealedCount( *pArcana ), 3.0f );
}

SW_TEST_CASE( ArcanaTest, DrinkAppliesTheEffectAndSpendsThePotion )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCatalogXML, "ArcanaTest" ) );
    AbilityCatalog abilities;
    SW_REQUIRE_TRUE( abilities.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_PotionVigor" durationPolicy="Instant"><Modifier attribute="Mana" op="Add" magnitude="30"/></AbilityEffect>
</AbilityCatalog>)",
                                                     "ArcanaTest" ) );
    GameObjectManager manager;
    GameObject* const pMage   = manager.createGameObject( hashed_string( "Mage" ) );
    ArcanaComponent*  pArcana = pMage->addComponent<ArcanaComponent>();
    ArcanaPotion      potion;
    potion._effect      = hashed_string( "vigor" );
    potion._item        = hashed_string( "potion" );
    potion._drinkEffect = hashed_string( "GE_PotionVigor" );
    pArcana->addPotion( potion );
    Inventory bag{ catalog, 8 };
    (void)bag.addItem( hashed_string( "potion" ), 1 );
    // 걸 곳이 없으면 물약을 쓰지 않는다.
    SW_EXPECT_FALSE( pArcana->drink( bag, hashed_string( "potion" ) ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "potion" ) ), 1 );

    AbilitySystemComponent* const pAbility = pMage->addComponent<AbilitySystemComponent>();
    pAbility->setCatalog( &abilities );
    (void)AbilitySystemComponentTestAccess::addAttributeSet( *pAbility, test::CombatAttributeTestUtil::makeCombatAttributeSet() );
    (void)pAbility->setAttributeBaseValue( CombatAttributes::mana(), 10.0f );
    SW_EXPECT_TRUE( pArcana->drink( bag, hashed_string( "potion" ) ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "potion" ) ), 0 );
    SW_EXPECT_NEAR( 40.0f, pAbility->attributes().findBaseValue( CombatAttributes::mana() ).value_or( 0.0f ), 0.01f );
}

SW_TEST_CASE( ArcanaTest, EnchantNeedsDisenchantedKnowledgeAndSoulGem )
{
    ItemCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kCatalogXML, "ArcanaTest" ) );
    GameObjectManager manager;
    ArcanaComponent*  pArcana = manager.createGameObject( hashed_string( "Mage" ) )->addComponent<ArcanaComponent>();
    fillArcana( *pArcana );
    Inventory bag{ catalog, 8 };
    (void)bag.addItem( hashed_string( "amulet" ), 1 );
    (void)bag.addItem( hashed_string( "sword" ), 1 );
    (void)bag.addItem( hashed_string( "gem" ), 2 );
    SW_EXPECT_FALSE( pArcana->enchant( bag, hashed_string( "sword" ), hashed_string( "might" ), hashed_string( "gem" ) ) );
    SW_EXPECT_TRUE( pArcana->disenchant( bag, hashed_string( "amulet" ) ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "amulet" ) ), 0 );
    SW_EXPECT_TRUE( pArcana->enchant( bag, hashed_string( "sword" ), hashed_string( "might" ), hashed_string( "gem" ) ) );
    SW_EXPECT_EQUAL( bag.getItemCount( hashed_string( "gem" ) ), 1 );
    // 이미 마법이 걸린 검에는 다시 못 건다.
    SW_EXPECT_FALSE( pArcana->enchant( bag, hashed_string( "sword" ), hashed_string( "might" ), hashed_string( "gem" ) ) );
    int32 attack = 0;
    for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
    {
        const InventorySlot* const pSlot = bag.findFilledSlot( slot );
        if ( pSlot != nullptr && pSlot->_listRoll.empty() == false )
            attack = pSlot->_listRoll.front()._value;
    }
    SW_EXPECT_EQUAL( attack, 8 );

    // 검을 끼면 마법의 값이 장비 능력치에 든다.
    Equipment equipment{ catalog, "Weapon", nullptr, nullptr };
    for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
    {
        const InventorySlot* const pSlot = bag.findFilledSlot( slot );
        if ( pSlot != nullptr && pSlot->_itemID == hashed_string( "sword" ) )
            SW_EXPECT_TRUE( equipment.equipFromInventory( bag, slot ) == EquipResult::Ok );
    }
    SW_EXPECT_EQUAL( equipment.sumStat( hashed_string( "attack" ) ), 8.0f );
}

SW_TEST_FILE_END()
