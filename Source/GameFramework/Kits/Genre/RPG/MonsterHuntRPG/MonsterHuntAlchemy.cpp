#include "pch.h"

#include "GameFramework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntAlchemy.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Reflection/TypeFqn.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "GameFramework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "GameFramework/Runtime/Gameplay/Inventory/Inventory.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw
{
    MonsterHuntAlchemy::MonsterHuntAlchemy()
        : _crafter{}
        , _listCharge{}
        , _listEffect{}
        , _pCatalog{ nullptr }
        , _pRecipeCatalog{ nullptr }
        , _pItemCatalog{ nullptr }
        , _oilID{}
        , _floatingToxicity{ 0.0f }
        , _oilHits{ 0 }
    {
    }

    void MonsterHuntAlchemy::initialize( const MonsterHuntCatalog& catalog, const RecipeCatalog& recipeCatalog, const ItemCatalog& itemCatalog )
    {
        _pCatalog       = &catalog;
        _pRecipeCatalog = &recipeCatalog;
        _pItemCatalog   = &itemCatalog;
        _crafter.initialize( recipeCatalog );
        _listCharge.clear();
        _listEffect.clear();
        _oilID            = hashed_string{};
        _floatingToxicity = 0.0f;
        _oilHits          = 0;
    }

    CraftResult MonsterHuntAlchemy::brew( const hashed_string& recipeID, Inventory& inoutInventory, const hashed_string& station, int32 level )
    {
        const CraftResult result = _crafter.craft( recipeID, inoutInventory, station, level );
        if ( result != CraftResult::Ok )
            return result;
        const RecipeDef* pRecipe = _pRecipeCatalog != nullptr ? _pRecipeCatalog->find( recipeID ) : nullptr;
        if ( pRecipe == nullptr )
            return result;
        for ( const auto& output : pRecipe->_outputs.getItems() )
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
        if ( pDef->_kind != MonsterHuntAlchemyKind::Potion && pDef->_kind != MonsterHuntAlchemyKind::Decoction )
            return MonsterHuntUseResult::WrongKind;
        const MonsterHuntUseResult result = evaluateUse( itemID, inventory, pDef->_kind );
        if ( result != MonsterHuntUseResult::Ok )
            return result;
        if ( pDef->_kind == MonsterHuntAlchemyKind::Decoction && isEffectActive( itemID ) )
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
        effect._remaining.start( Duration::fromSeconds( pDef->_duration ) );
        if ( pDef->_kind == MonsterHuntAlchemyKind::Decoction )
            effect._lockedToxicity = pDef->_toxicity;
        else
            _floatingToxicity += pDef->_toxicity;
        // 같은 물약을 다시 마시면 시간만 새로 시작한다. 효과는 겹치지 않는다(독성은 다시 오른다).
        for ( MonsterHuntActiveEffect& active : _listEffect )
        {
            if ( active._itemID == itemID )
            {
                active._remaining.extendTo( Duration::fromSeconds( effect._remaining.getRemaining() ) );
                return MonsterHuntUseResult::Ok;
            }
        }
        _listEffect.push_back( effect );
        return MonsterHuntUseResult::Ok;
    }

    MonsterHuntUseResult MonsterHuntAlchemy::applyOil( const hashed_string& itemID, const Inventory& inventory )
    {
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID );
        if ( pDef == nullptr )
            return MonsterHuntUseResult::UnknownItem;
        const MonsterHuntUseResult result = evaluateUse( itemID, inventory, MonsterHuntAlchemyKind::Oil );
        if ( result != MonsterHuntUseResult::Ok )
            return result;
        spendCharge( itemID );
        _oilID   = itemID;
        _oilHits = pDef->_hits;
        return MonsterHuntUseResult::Ok;
    }

    MonsterHuntUseResult MonsterHuntAlchemy::throwBomb( const hashed_string& itemID, const Inventory& inventory, hashed_string& outElement )
    {
        outElement                             = hashed_string{};
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID );
        if ( pDef == nullptr )
            return MonsterHuntUseResult::UnknownItem;
        const MonsterHuntUseResult result = evaluateUse( itemID, inventory, MonsterHuntAlchemyKind::Bomb );
        if ( result != MonsterHuntUseResult::Ok )
            return result;
        spendCharge( itemID );
        outElement = pDef->_element;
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
        if ( _pCatalog == nullptr )
            return false;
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
        if ( deltaTime <= 0.0f || _pCatalog == nullptr )
            return;
        _floatingToxicity = MathUtil::max( 0.0f, _floatingToxicity - _pCatalog->getAlchemy()._toxicityDecay * deltaTime );
        for ( size_t index = _listEffect.size(); index > 0; --index )
        {
            MonsterHuntActiveEffect& effect = _listEffect[index - 1];
            effect._remaining.update( frameTime );
            if ( effect._remaining.isActive() == false )
                _listEffect.erase( _listEffect.begin() + static_cast<ptrdiff_t>( index - 1 ) );
        }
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
        SW_ASSERT( _pCatalog != nullptr ); // 부르는 곳은 정의를 찾은 뒤의 `evaluateDrink` 하나다 — 정의는 카탈로그에서 나온다
        return _pCatalog->getAlchemy()._maxToxicity;
    }

    int32 MonsterHuntAlchemy::getCharges( const hashed_string& itemID ) const
    {
        for ( const ChargeEntry& entry : _listCharge )
        {
            if ( entry._itemID == itemID )
                return entry._charges;
        }
        return 0;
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
        return _pItemCatalog != nullptr ? _pItemCatalog->findFragment<MonsterHuntAlchemyFragment>( itemID ) : nullptr;
    }

    MonsterHuntAlchemy::ChargeEntry* MonsterHuntAlchemy::findCharge( const hashed_string& itemID )
    {
        return VectorUtil::findBy<&ChargeEntry::_itemID>( _listCharge, itemID );
    }

    MonsterHuntUseResult MonsterHuntAlchemy::evaluateUse( const hashed_string& itemID, const Inventory& inventory, MonsterHuntAlchemyKind kind ) const
    {
        const MonsterHuntAlchemyFragment* pDef = findDef( itemID );
        if ( pDef == nullptr )
            return MonsterHuntUseResult::UnknownItem;
        if ( pDef->_kind != kind )
            return MonsterHuntUseResult::WrongKind;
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
        if ( io.check( _pCatalog != nullptr && _pItemCatalog != nullptr ) == false )
            return;
        const auto isKnownItem = [&]( const hashed_string& itemID )
        { return io.isWriting() || findDef( itemID ) != nullptr; };
        io.reflected( *this );
        io.value( _crafter ); // 리플렉션 밖 값 — 제작기는 제 본문, 효과는 남은 시간(`Countdown`)이 손 코덱이다
        // 효과마다 이름(4) + 남은 시간(4) + 묶인 독성(4) 바이트
        io.list( _listEffect, 12, [&]( MonsterHuntActiveEffect& effect )
        {
            io.value( effect._itemID );
            io.value( effect._remaining );
            io.value( effect._lockedToxicity );
            io.check( isKnownItem( effect._itemID ) && 0.0f <= effect._lockedToxicity ); // 음수는 총 독성을 깎고, NaN 은 독성 판정을 모두 통과시킨다
        } );
        // 카탈로그 · 칸 사이 검사만 손으로 — 칸마다의 범위는 `PROPERTY( Min )` 이 지킨다
        for ( const ChargeEntry& charge : _listCharge )
        {
            io.check( isKnownItem( charge._itemID ) );
        }
        // 적중 횟수가 다하면 오일 이름도 지운다(`consumeOilHit`)
        io.check( ( _oilID.empty() || isKnownItem( _oilID ) ) && _oilID.empty() == ( _oilHits == 0 ) );
    }

} // namespace sw
