#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntAlchemy.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    MonsterHuntAlchemy::MonsterHuntAlchemy( const MonsterHuntCatalog& catalog, const RecipeCatalog& recipeCatalog, const ItemCatalog& itemCatalog )
        : _crafter{ recipeCatalog }
        , _pCatalog{ &catalog }
        , _pRecipeCatalog{ &recipeCatalog }
        , _pItemCatalog{ &itemCatalog }
    {
    }

    CraftResult MonsterHuntAlchemy::brew( const hashed_string& recipeID, Inventory& inoutInventory, const hashed_string& station, int32 level )
    {
        const CraftResult result = _crafter.craft( recipeID, inoutInventory, station, level );
        if ( result != CraftResult::Ok )
            return result;
        const RecipeDef* pRecipe = _pRecipeCatalog->find( recipeID );
        if ( pRecipe == nullptr )
            return result;
        for ( const ItemStack& output : pRecipe->_outputs.getItems() )
        {
            refill( output._itemID ); // 갓 만든 것은 가득 채운다(연금술 조각이 없는 결과는 `refill` 이 건너뛴다)
        }
        return result;
    }

    MonsterHuntUseResult MonsterHuntAlchemy::evaluateDrink( const hashed_string& itemID, const Inventory& inventory ) const
    {
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID );
        if ( pDef == nullptr )
            return MonsterHuntUseResult::UnknownItem;
        if ( pDef->_type != MonsterHuntAlchemyType::Potion && pDef->_type != MonsterHuntAlchemyType::Decoction )
            return MonsterHuntUseResult::WrongType;
        const MonsterHuntUseResult result = evaluateUse( itemID, inventory, pDef->_type );
        if ( result != MonsterHuntUseResult::Ok )
            return result;
        if ( pDef->_type == MonsterHuntAlchemyType::Decoction && isEffectActive( itemID ) )
            return MonsterHuntUseResult::AlreadyActive;
        if ( getToxicity() + pDef->_toxicity > getMaxToxicity() + MathUtil::kLooseEpsilon )
            return MonsterHuntUseResult::TooToxic;
        return MonsterHuntUseResult::Ok;
    }

    MonsterHuntUseResult MonsterHuntAlchemy::drink( const hashed_string& itemID, const Inventory& inventory )
    {
        const MonsterHuntUseResult result = evaluateDrink( itemID, inventory );
        if ( result != MonsterHuntUseResult::Ok )
            return result;
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID );
        spendCharge( itemID );
        MonsterHuntActiveEffect effect;
        effect._itemID = itemID;
        effect._remaining.start( pDef->_duration );
        if ( pDef->_type == MonsterHuntAlchemyType::Decoction )
            effect._lockedToxicity = pDef->_toxicity;
        else
            _floatingToxicity += pDef->_toxicity;
        // 같은 물약을 다시 마시면 시간만 새로 시작한다. 효과는 겹치지 않는다(독성은 다시 오른다).
        for ( MonsterHuntActiveEffect& active : _listEffect )
        {
            if ( active._itemID == itemID )
            {
                active._remaining.extendTo( pDef->_duration );
                return MonsterHuntUseResult::Ok;
            }
        }
        _listEffect.push_back( effect );
        return MonsterHuntUseResult::Ok;
    }

    MonsterHuntUseResult MonsterHuntAlchemy::applyOil( const hashed_string& itemID, const Inventory& inventory )
    {
        const MonsterHuntUseResult result = evaluateUse( itemID, inventory, MonsterHuntAlchemyType::Oil );
        if ( result != MonsterHuntUseResult::Ok )
            return result;
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID ); // `evaluateUse` 가 정의가 있음을 보았다
        spendCharge( itemID );
        _oilID   = itemID;
        _oilHits = pDef->_hits;
        return MonsterHuntUseResult::Ok;
    }

    MonsterHuntUseResult MonsterHuntAlchemy::throwBomb( const hashed_string& itemID, const Inventory& inventory, hashed_string& outElement )
    {
        outElement                        = hashed_string{};
        const MonsterHuntUseResult result = evaluateUse( itemID, inventory, MonsterHuntAlchemyType::Bomb );
        if ( result != MonsterHuntUseResult::Ok )
            return result;
        spendCharge( itemID );
        outElement = findDef( itemID )->_element; // `evaluateUse` 가 정의가 있음을 보았다
        return MonsterHuntUseResult::Ok;
    }

    hashed_string MonsterHuntAlchemy::consumeOilHit()
    {
        if ( _oilHits <= 0 )
            return hashed_string{};
        const hashed_string element = getOilElement();
        if ( --_oilHits == 0 )
            _oilID = hashed_string{};
        return element;
    }

    bool MonsterHuntAlchemy::meditate( Inventory& inoutInventory )
    {
        for ( const hashed_string& alcoholID : _pCatalog->getAlchemy()._listAlcohol )
        {
            if ( inoutInventory.hasItem( alcoholID ) == false || inoutInventory.consumeItem( alcoholID, 1 ) == false )
                continue;
            for ( const ItemDef& item : _pItemCatalog->getAll() )
            {
                if ( item.findFragment<MonsterHuntAlchemyFragment>() != nullptr && inoutInventory.hasItem( item._id ) )
                    refill( item._id );
            }
            return true;
        }
        return false;
    }

    void MonsterHuntAlchemy::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        _floatingToxicity = MathUtil::max( 0.0f, _floatingToxicity - _pCatalog->getAlchemy()._toxicityDecay * deltaTime );
        VectorUtil::removeIf( _listEffect, [frameTime]( MonsterHuntActiveEffect& effect )
        {
            effect._remaining.update( frameTime );
            return effect._remaining.isActive() == false;
        } );
    }

    float32 MonsterHuntAlchemy::getToxicity() const
    {
        float32 toxicity = _floatingToxicity;
        for ( const MonsterHuntActiveEffect& effect : _listEffect )
        {
            toxicity += effect._lockedToxicity;
        }
        return toxicity;
    }

    float32 MonsterHuntAlchemy::getMaxToxicity() const
    {
        return _pCatalog->getAlchemy()._maxToxicity;
    }

    int32 MonsterHuntAlchemy::getCharges( const hashed_string& itemID ) const
    {
        const ChargeEntry* pEntry = VectorUtil::findBy<&ChargeEntry::_itemID>( _listCharge, itemID );
        return pEntry != nullptr ? pEntry->_charges : 0;
    }

    bool MonsterHuntAlchemy::isEffectActive( const hashed_string& itemID ) const
    {
        return VectorUtil::containsBy<&MonsterHuntActiveEffect::_itemID>( _listEffect, itemID );
    }

    hashed_string MonsterHuntAlchemy::getOilElement() const
    {
        const MonsterHuntAlchemyFragment* pDef = _oilHits > 0 ? findDef( _oilID ) : nullptr;
        return pDef != nullptr ? pDef->_element : hashed_string{};
    }

    const MonsterHuntAlchemyFragment* MonsterHuntAlchemy::findDef( const hashed_string& itemID ) const
    {
        return _pItemCatalog->findFragment<MonsterHuntAlchemyFragment>( itemID );
    }

    MonsterHuntAlchemy::ChargeEntry* MonsterHuntAlchemy::findCharge( const hashed_string& itemID )
    {
        return VectorUtil::findBy<&ChargeEntry::_itemID>( _listCharge, itemID );
    }

    MonsterHuntUseResult MonsterHuntAlchemy::evaluateUse( const hashed_string& itemID, const Inventory& inventory, MonsterHuntAlchemyType type ) const
    {
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID );
        if ( pDef == nullptr )
            return MonsterHuntUseResult::UnknownItem;
        if ( pDef->_type != type )
            return MonsterHuntUseResult::WrongType;
        if ( inventory.hasItem( itemID ) == false )
            return MonsterHuntUseResult::NotInInventory;
        if ( getCharges( itemID ) <= 0 )
            return MonsterHuntUseResult::NoCharges;
        return MonsterHuntUseResult::Ok;
    }

    void MonsterHuntAlchemy::refill( const hashed_string& itemID )
    {
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID );
        if ( pDef == nullptr )
            return;
        ChargeEntry* pEntry = findCharge( itemID );
        if ( pEntry == nullptr )
        {
            _listCharge.push_back( ChargeEntry{ itemID, 0 } );
            pEntry = &_listCharge.back();
        }
        pEntry->_charges = pDef->_charges;
    }

    void MonsterHuntAlchemy::spendCharge( const hashed_string& itemID )
    {
        ChargeEntry* pEntry = findCharge( itemID );
        if ( pEntry != nullptr && pEntry->_charges > 0 )
            --pEntry->_charges;
    }

    void MonsterHuntAlchemy::serializeState( StateIO& io )
    {
        const auto isKnownItem = [&]( const hashed_string& itemID )
        { return io.isWriting() || findDef( itemID ) != nullptr; };
        io.reflected( *this ); // 제작기 · 충전 · 도는 효과 · 오일 · 독성. 묶인 독성의 음수는 칸의 Min, NaN 은 실수 읽기가 거절한다
        // 카탈로그 · 칸 사이 검사만 손으로 — 칸마다의 범위는 `PROPERTY( Min )` 이 지킨다
        for ( const MonsterHuntActiveEffect& effect : _listEffect )
        {
            io.validate( isKnownItem( effect._itemID ) );
        }
        for ( const ChargeEntry& charge : _listCharge )
        {
            io.validate( isKnownItem( charge._itemID ) );
        }
        // 적중 횟수가 다하면 오일 이름도 지운다(`consumeOilHit`)
        io.validate( ( _oilID.empty() || isKnownItem( _oilID ) ) && _oilID.empty() == ( _oilHits == 0 ) );
    }

} // namespace sw
