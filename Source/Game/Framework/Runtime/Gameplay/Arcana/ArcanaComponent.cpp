#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Arcana/ArcanaComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 아이템 하나를 받는 행동의 칸입니다(`arcana.taste(alchemy_moonbell)`). */
    REFLECT()
    struct ArcanaItemActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Item id" )
        CatalogKey<ItemDef> _item{};
    };

    /** @brief `arcana.brew(first, second)` 의 칸입니다. */
    REFLECT()
    struct ArcanaBrewActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "First ingredient item id" )
        CatalogKey<ItemDef> _first{};
        PROPERTY( Required, Tooltip = "Second ingredient item id" )
        CatalogKey<ItemDef> _second{};
    };

    /** @brief `arcana.enchant(item, enchantment, gem)` 의 칸입니다. */
    REFLECT()
    struct ArcanaEnchantActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Equipment item id" )
        CatalogKey<ItemDef> _item{};
        PROPERTY( Required, Tooltip = "Learned enchantment id" )
        hashed_string _enchantment{};
        PROPERTY( Required, Tooltip = "Soul gem item id" )
        CatalogKey<ItemDef> _gem{};
    };

    namespace
    {
        SW_COMPONENT_STATE_CODEC( ArcanaComponent )

        struct ArcanaComponentInternal
        {
            /** @brief 행동 대상의 연금 컴포넌트와 열린 가방으로 @p run 을 부릅니다. */
            template <typename Run>
            static ActionResult runOnBag( ActionContext& context, const Run& run )
            {
                GameObject* const         pTarget = GameplayAuthorityInfo::findActionTarget( context, GameplayAuthority::Server );
                ArcanaComponent* const    pArcana = pTarget != nullptr ? pTarget->getComponent<ArcanaComponent>() : nullptr;
                InventoryComponent* const pBag    = pTarget != nullptr ? InventoryComponent::findForUser( *pTarget ) : nullptr;
                const bool                bReady  = pArcana != nullptr && pBag != nullptr && pBag->isOpen();
                return bReady && run( *pArcana, pBag->requireInventory() ) ? ActionResult::Succeeded : ActionResult::Failed;
            }

            static ActionResult runTakeSupplies( ActionContext& context, const EmptyParams& )
            {
                return runOnBag( context, []( ArcanaComponent& arcana, Inventory& bag )
                { return arcana.takeSupplies( bag ); } );
            }

            static ActionResult runBrew( ActionContext& context, const ArcanaBrewActionParams& params )
            {
                return runOnBag( context, [&params]( ArcanaComponent& arcana, Inventory& bag )
                { return arcana.brew( bag, params._first.key(), params._second.key() ); } );
            }

            static ActionResult runTaste( ActionContext& context, const ArcanaItemActionParams& params )
            {
                return runOnBag( context, [&params]( ArcanaComponent& arcana, Inventory& bag )
                { return arcana.taste( bag, params._item.key() ); } );
            }

            static ActionResult runDrink( ActionContext& context, const ArcanaItemActionParams& params )
            {
                return runOnBag( context, [&params]( ArcanaComponent& arcana, Inventory& bag )
                { return arcana.drink( bag, params._item.key() ); } );
            }

            static ActionResult runDisenchant( ActionContext& context, const ArcanaItemActionParams& params )
            {
                return runOnBag( context, [&params]( ArcanaComponent& arcana, Inventory& bag )
                { return arcana.disenchant( bag, params._item.key() ); } );
            }

            static ActionResult runEnchant( ActionContext& context, const ArcanaEnchantActionParams& params )
            {
                return runOnBag( context, [&params]( ArcanaComponent& arcana, Inventory& bag )
                { return arcana.enchant( bag, params._item.key(), params._enchantment, params._gem.key() ); } );
            }
        };

        SW_GAME_ACTION( ArcanaTakeSupplies, "arcana.takeSupplies", EmptyParams, &ArcanaComponentInternal::runTakeSupplies );
        SW_GAME_ACTION( ArcanaBrew, "arcana.brew", ArcanaBrewActionParams, &ArcanaComponentInternal::runBrew );
        SW_GAME_ACTION( ArcanaTaste, "arcana.taste", ArcanaItemActionParams, &ArcanaComponentInternal::runTaste );
        SW_GAME_ACTION( ArcanaDrink, "arcana.drink", ArcanaItemActionParams, &ArcanaComponentInternal::runDrink );
        SW_GAME_ACTION( ArcanaDisenchant, "arcana.disenchant", ArcanaItemActionParams, &ArcanaComponentInternal::runDisenchant );
        SW_GAME_ACTION( ArcanaEnchant, "arcana.enchant", ArcanaEnchantActionParams, &ArcanaComponentInternal::runEnchant );
    } // namespace

    ArcanaComponent::ArcanaComponent( GameObject& owner )
        : Component{ owner }
        , _bSuppliesTaken{ SW_FALSE }
    {
    }

    bool ArcanaComponent::takeSupplies( Inventory& bag )
    {
        if ( _bSuppliesTaken == SW_TRUE || _listSupply.empty() )
            return false;
        ScopedRollback<Inventory> rollback{ bag };
        for ( const ItemStack& supply : _listSupply )
        {
            if ( bag.addItem( supply._item.key(), supply._count ) != supply._count )
                return false;
        }
        rollback.commit();
        _bSuppliesTaken = SW_TRUE;
        return true;
    }

    bool ArcanaComponent::brew( Inventory& bag, const hashed_string& first, const hashed_string& second )
    {
        const ArcanaIngredient* const pFirst  = VectorUtil::findBy<&ArcanaIngredient::_item>( _listIngredient, first );
        const ArcanaIngredient* const pSecond = VectorUtil::findBy<&ArcanaIngredient::_item>( _listIngredient, second );
        const bool                    bKnown  = pFirst != nullptr && pSecond != nullptr && pFirst != pSecond;
        if ( bKnown == false )
            return false;
        vector<hashed_string> listShared;
        const ArcanaPotion*   pPotion = nullptr;
        for ( const hashed_string& effect : pFirst->_listEffect )
        {
            if ( VectorUtil::contains( pSecond->_listEffect, effect ) == false )
                continue;
            listShared.push_back( effect );
            if ( pPotion == nullptr )
                pPotion = VectorUtil::findBy<&ArcanaPotion::_effect>( _listPotion, effect );
        }
        if ( pPotion == nullptr )
            return false;
        ScopedRollback<Inventory> rollback{ bag };
        const bool                bSpent = bag.consumeItem( first, 1 ) && bag.consumeItem( second, 1 );
        if ( bSpent == false || bag.addItem( pPotion->_item, 1 ) != 1 )
            return false;
        rollback.commit();
        for ( const hashed_string& effect : listShared )
        {
            reveal( first, effect );
            reveal( second, effect );
        }
        return true;
    }

    bool ArcanaComponent::taste( Inventory& bag, const hashed_string& item )
    {
        const ArcanaIngredient* const pIngredient = VectorUtil::findBy<&ArcanaIngredient::_item>( _listIngredient, item );
        const bool                    bKnown      = pIngredient != nullptr && pIngredient->_listEffect.empty() == false;
        if ( bKnown == false || bag.consumeItem( item, 1 ) == false )
            return false;
        reveal( item, pIngredient->_listEffect.front() );
        return true;
    }

    bool ArcanaComponent::drink( Inventory& bag, const hashed_string& item )
    {
        const ArcanaPotion* const     pPotion = VectorUtil::findBy<&ArcanaPotion::_item>( _listPotion, item );
        AbilitySystemComponent* const pCaster = getOwner().getComponent<AbilitySystemComponent>();
        const bool                    bHasUse = pPotion != nullptr && pPotion->_drinkEffect.empty() == false;
        if ( bHasUse == false || pCaster == nullptr )
            return false;
        // 걸 수 있는 것을 먼저 확인한다 — 카탈로그에 없는 이펙트에 물약을 잃지 않는다.
        const AbilityEffectSpec effect = pCaster->makeOutgoingSpecByID( pPotion->_drinkEffect );
        if ( effect.isValid() == false || bag.consumeItem( item, 1 ) == false )
            return false;
        (void)pCaster->applyEffectSpecToTarget( effect, pCaster ); // 틱 중이면 미뤄 걸려 핸들이 없다
        return true;
    }

    bool ArcanaComponent::disenchant( Inventory& bag, const hashed_string& item )
    {
        const ArcanaEnchantment* const pEnchantment = VectorUtil::findBy<&ArcanaEnchantment::_sourceItem>( _listEnchantment, CatalogKey<ItemDef>{ item } );
        if ( pEnchantment == nullptr || VectorUtil::contains( _listKnownEnchantment, pEnchantment->_id ) )
            return false;
        if ( bag.consumeItem( item, 1 ) == false )
            return false;
        _listKnownEnchantment.push_back( pEnchantment->_id );
        return true;
    }

    bool ArcanaComponent::enchant( Inventory& bag, const hashed_string& item, const hashed_string& enchantmentID, const hashed_string& gem )
    {
        const ArcanaEnchantment* const pEnchantment = VectorUtil::findBy<&ArcanaEnchantment::_id>( _listEnchantment, enchantmentID );
        const ArcanaSoulGem* const     pGem         = VectorUtil::findBy<&ArcanaSoulGem::_item>( _listSoulGem, gem );
        const ItemDef* const           pDef         = bag.getCatalog().find( item );
        const bool                     bLearned     = pEnchantment != nullptr && VectorUtil::contains( _listKnownEnchantment, enchantmentID );
        const bool                     bTarget      = pDef != nullptr && pDef->isEquipment() && pDef->_optionCount == 0;
        const bool                     bReady       = bLearned && bTarget;
        if ( bReady == false || pGem == nullptr )
            return false;
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot* const pSlot = bag.findFilledSlot( slot );
            const bool                 bFree = pSlot != nullptr && pSlot->_itemID == item && pSlot->_listRoll.empty();
            if ( bFree == false )
                continue;
            InventorySlot updated = *pSlot;
            RolledOption  option;
            option._id    = pEnchantment->_statID;
            option._value = MathUtil::max( 1, static_cast<int32>( static_cast<float32>( pEnchantment->_value ) * pGem->_scale ) );
            updated._listRoll.push_back( option );
            ScopedRollback<Inventory> rollback{ bag };
            const bool                bSpent = bag.consumeItem( gem, 1 );
            if ( bSpent == false || bag.setSlotInstance( slot, updated ) == false )
                return false;
            rollback.commit();
            ++_enchantedCount;
            return true;
        }
        return false;
    }

    void ArcanaComponent::reveal( const hashed_string& item, const hashed_string& effect )
    {
        const bool bKnown = ContainerUtil::containsIf( _listRevealed, [&item, &effect]( const ArcanaReveal& revealed )
        { return revealed._item == item && revealed._effect == effect; } );
        if ( bKnown )
            return;
        ArcanaReveal revealed;
        revealed._item   = item;
        revealed._effect = effect;
        _listRevealed.push_back( revealed );
    }

    void ArcanaComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }
} // namespace sw

#include "ArcanaComponent.cpp.gen.inl"
