#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

namespace sw
{
    namespace
    {
        struct EquipmentInternal
        {
            /** @brief 슬롯 상태가 같은지 비교합니다. 버전을 올릴지 판단하는 데 씁니다. */
            static bool isSameSlot( const EquipmentSlot& lhs, const EquipmentSlot& rhs ) { return lhs._bSuppressed == rhs._bSuppressed && lhs._item.isSameContent( rhs._item ); }

            /** @brief 정리는 슬롯 수의 두 배 안에 끝난다. 넘으면 데이터에 순환이 있다는 뜻이다. 로드 단계에서 막지만 방어용으로 둔다. */
            static size_t computeSettleLimit( size_t slotCount ) { return slotCount * 2 + 2; }
        };
    } // namespace

    Equipment::Equipment( const ItemCatalog& catalog, string_view slotLayout, const IEquipmentSetLookup* pSetLookup, const EquipmentCharacterContext* pCharacter )
        : _listSlot{}
        , _pCatalog{ &catalog }
        , _pSetLookup{ pSetLookup }
        , _pCharacter{ pCharacter }
        , _revision{ 1 }
    {
        StringUtil::forEachToken( slotLayout, ", ", [&]( string_view token )
        {
            EquipmentSlot     slot;
            const size_t      colon = token.find( ':' );
            const string_view name  = colon == string_view::npos ? token : token.substr( 0, colon );
            slot._name              = hashed_string( name );
            slot._accept            = hashed_string( colon == string_view::npos ? name : token.substr( colon + 1 ) );
            _listSlot.push_back( slot );
        } );
    }

    optional<int32> Equipment::findSlotIndex( const hashed_string& slot ) const
    {
        return VectorUtil::findIndexBy<&EquipmentSlot::_name, int32>( _listSlot, slot );
    }

    bool Equipment::isEveryConditionMet( const ItemDef& def, const vector<EquipmentSlot>& listSlot, int32 slotIndex ) const
    {
        const EquipmentCharacterContext  noCharacter;
        const EquipmentCharacterContext& character = _pCharacter != nullptr ? *_pCharacter : noCharacter;
        for ( const EquipmentCondition& condition : def._listEquipCondition )
        {
            if ( EquipmentCondition::isMet( condition, listSlot, slotIndex, *_pCatalog, _pSetLookup, character ) == false )
                return false;
        }
        return true;
    }

    bool Equipment::canBodyWear( const hashed_string& itemID ) const
    {
        return _pCharacter == nullptr || _pCharacter->_canBodyWear.isBound() == false || _pCharacter->_canBodyWear( itemID );
    }

    bool Equipment::isExcludedByWorn( const hashed_string& itemID, const vector<EquipmentSlot>& listSlot, int32 selfSlotIndex ) const
    {
        const ItemDef* pDef = _pCatalog->find( itemID );
        for ( size_t index = 0; index < listSlot.size(); ++index )
        {
            const InventorySlot& other = listSlot[index]._item;
            if ( static_cast<int32>( index ) == selfSlotIndex || other.isEmpty() )
                continue;
            if ( _pSetLookup != nullptr && _pSetLookup->isExclusive( itemID, other._itemID ) )
                return true;
            const ItemDef* pOtherDef = _pCatalog->find( other._itemID );
            const bool     bGrouped  = pDef != nullptr && pOtherDef != nullptr && pDef->_uniqueEquipGroup.empty() == false;
            if ( bGrouped && pDef->_uniqueEquipGroup == pOtherDef->_uniqueEquipGroup )
                return true;
        }
        return false;
    }

    EquipResult Equipment::settleConditions( vector<EquipmentSlot>& inoutListSlot, bool bAllowRefuse, vector<InventorySlot>& outListRemoved ) const
    {
        const size_t limit = EquipmentInternal::computeSettleLimit( inoutListSlot.size() );
        for ( size_t pass = 0; pass < limit; ++pass )
        {
            bool bChanged = false;
            for ( size_t slotIndex = 0; slotIndex < inoutListSlot.size(); ++slotIndex )
            {
                EquipmentSlot& slot = inoutListSlot[slotIndex];
                if ( slot._item.isEmpty() )
                {
                    slot._bSuppressed = SW_FALSE;
                    continue;
                }
                const ItemDef* pDef      = _pCatalog->find( slot._item._itemID );
                const bool     bBodyFits = canBodyWear( slot._item._itemID ); // 몸이 바뀌어 못 입게 된 것도 깨진 조건과 같이 정리한다
                const bool     bNoRule   = pDef != nullptr && pDef->hasEquipConditions() == false && bBodyFits && slot._bSuppressed == SW_FALSE;
                if ( pDef == nullptr || bNoRule )
                    continue;
                const bool bMet = bBodyFits && isEveryConditionMet( *pDef, inoutListSlot, static_cast<int32>( slotIndex ) );
                if ( bMet )
                {
                    if ( slot._bSuppressed == SW_TRUE )
                    {
                        slot._bSuppressed = SW_FALSE;
                        bChanged          = true;
                    }
                    continue;
                }
                if ( slot._bSuppressed == SW_TRUE )
                    continue;
                if ( pDef->_breakPolicy == EquipBreakPolicy::RefuseUnequip && bAllowRefuse )
                    return EquipResult::RefusedByDependent;
                if ( pDef->_breakPolicy == EquipBreakPolicy::UnequipTogether )
                {
                    outListRemoved.push_back( slot._item );
                    slot._item = InventorySlot{};
                }
                else
                {
                    slot._bSuppressed = SW_TRUE;
                }
                bChanged = true;
            }
            if ( bChanged == false )
                return EquipResult::Ok;
        }
        return EquipResult::Ok;
    }

    EquipResult Equipment::makeTrialEquip( const optional<int32> foundSlot, const InventorySlot& item, vector<EquipmentSlot>& outListSlot, vector<InventorySlot>& outListRemoved ) const
    {
        outListRemoved.clear();
        if ( foundSlot.has_value() == false )
            return EquipResult::UnknownSlot;
        const int32    slotIndex = *foundSlot;
        const ItemDef* pDef      = _pCatalog->find( item._itemID );
        if ( pDef == nullptr || item.isEmpty() )
            return EquipResult::UnknownItem;
        if ( pDef->_equipSlot != _listSlot[static_cast<size_t>( slotIndex )]._accept )
            return EquipResult::WrongSlot;
        outListSlot           = _listSlot;
        EquipmentSlot& target = outListSlot[static_cast<size_t>( slotIndex )];
        if ( target._item.isEmpty() == false )
            outListRemoved.push_back( target._item );
        target._item        = item;
        target._item._count = 1;
        target._bSuppressed = SW_FALSE;
        if ( isExcludedByWorn( item._itemID, outListSlot, slotIndex ) )
            return EquipResult::Excluded;
        if ( canBodyWear( item._itemID ) == false )
            return EquipResult::BodyUnsupported;
        if ( isEveryConditionMet( *pDef, outListSlot, slotIndex ) == false )
            return EquipResult::ConditionNotMet;
        return settleConditions( outListSlot, true, outListRemoved );
    }

    void Equipment::commitSlots( vector<EquipmentSlot>&& listSlot )
    {
        bool bChanged = listSlot.size() != _listSlot.size();
        for ( size_t index = 0; bChanged == false && index < listSlot.size(); ++index )
        {
            bChanged = EquipmentInternal::isSameSlot( listSlot[index], _listSlot[index] ) == false;
        }
        _listSlot = std::move( listSlot );
        if ( bChanged )
            ++_revision;
    }

    void Equipment::settleCharacterChange( Inventory& inventory )
    {
        vector<EquipmentSlot> listTrial = _listSlot;
        vector<InventorySlot> listRemoved;
        // 캐릭터 쪽 변화는 거부할 수 없다. 거부 정책인 아이템도 숨김으로 둔다.
        (void)settleConditions( listTrial, false, listRemoved );
        for ( const InventorySlot& removed : listRemoved )
        {
            inventory.addStackOrOverflow( removed );
        }
        commitSlots( std::move( listTrial ) );
    }

    EquipResult Equipment::evaluateEquip( const hashed_string& slot, const hashed_string& itemID ) const
    {
        InventorySlot item;
        item._itemID = itemID;
        item._count  = 1;
        vector<EquipmentSlot> listTrial;
        vector<InventorySlot> listRemoved;
        return makeTrialEquip( findSlotIndex( slot ), item, listTrial, listRemoved );
    }

    hashed_string Equipment::findSlotFor( const hashed_string& itemID ) const
    {
        hashed_string  firstMatch{};
        const ItemDef* pDef = _pCatalog->find( itemID );
        if ( pDef == nullptr || pDef->isEquipment() == false )
            return firstMatch;
        for ( const EquipmentSlot& equipSlot : _listSlot )
        {
            if ( equipSlot._accept != pDef->_equipSlot )
                continue;
            if ( equipSlot._item.isEmpty() )
            {
                firstMatch = equipSlot._name;
                return firstMatch;
            }
            if ( firstMatch.empty() )
                firstMatch = equipSlot._name;
        }
        return firstMatch;
    }

    EquipResult Equipment::equip( const hashed_string& slot, const InventorySlot& item, vector<InventorySlot>& outListRemoved )
    {
        vector<EquipmentSlot> listTrial;
        const EquipResult     result = makeTrialEquip( findSlotIndex( slot ), item, listTrial, outListRemoved );
        if ( result != EquipResult::Ok )
        {
            outListRemoved.clear();
            return result;
        }
        commitSlots( std::move( listTrial ) );
        return EquipResult::Ok;
    }

    EquipResult Equipment::unequip( const hashed_string& slot, vector<InventorySlot>& outListRemoved )
    {
        outListRemoved.clear();
        const optional<int32> foundSlot = findSlotIndex( slot );
        if ( foundSlot.has_value() == false )
            return EquipResult::UnknownSlot;
        const int32 slotIndex = *foundSlot;
        if ( _listSlot[static_cast<size_t>( slotIndex )]._item.isEmpty() )
            return EquipResult::EmptySlot;
        vector<EquipmentSlot> listTrial = _listSlot;
        EquipmentSlot&        target    = listTrial[static_cast<size_t>( slotIndex )];
        outListRemoved.push_back( target._item );
        target._item             = InventorySlot{};
        target._bSuppressed      = SW_FALSE;
        const EquipResult result = settleConditions( listTrial, true, outListRemoved );
        if ( result != EquipResult::Ok )
        {
            outListRemoved.clear();
            return result;
        }
        commitSlots( std::move( listTrial ) );
        return EquipResult::Ok;
    }

    EquipResult Equipment::equipFromInventory( Inventory& inventory, int32 inventorySlot, const hashed_string& slot )
    {
        const InventorySlot* pSource = inventory.findFilledSlot( inventorySlot );
        if ( pSource == nullptr )
            return EquipResult::UnknownItem;
        const InventorySlot source     = *pSource;
        const hashed_string targetSlot = slot.empty() ? findSlotFor( source._itemID ) : slot;
        if ( targetSlot.empty() )
            return EquipResult::WrongSlot; // 그 아이템을 받는 슬롯이 없다
        const EquipResult evaluated = evaluateEquip( targetSlot, source._itemID );
        if ( evaluated != EquipResult::Ok )
            return evaluated;
        // 하나를 꺼내고 벗은 것은 인벤토리로 보낸다. 하나라도 공간이 없으면 두 쪽을 모두 되돌린다.
        ScopedRollback<Inventory>             inventoryRollback{ inventory };
        ScopedRollback<vector<EquipmentSlot>> slotsRollback{ _listSlot };
        ScopedRollback<uint32>                revisionRollback{ _revision };
        const InventorySlot                   taken = inventory.takeFromSlot( inventorySlot, 1 );
        vector<InventorySlot>                 listRemoved;
        (void)equip( targetSlot, taken, listRemoved );
        if ( inventory.addStacks( listRemoved, inventoryRollback ) == false )
            return EquipResult::InventoryFull;
        inventoryRollback.commit();
        slotsRollback.commit();
        revisionRollback.commit();
        return EquipResult::Ok;
    }

    bool Equipment::unequipToInventory( const hashed_string& slot, Inventory& inventory )
    {
        ScopedRollback<vector<EquipmentSlot>> slotsRollback{ _listSlot };
        ScopedRollback<uint32>                revisionRollback{ _revision };
        vector<InventorySlot>                 listRemoved;
        if ( unequip( slot, listRemoved ) != EquipResult::Ok )
            return false;
        if ( inventory.addStacks( listRemoved ) == false ) // 넣지 못하면 가방은 그대로다 — 장비만 되돌린다
            return false;
        slotsRollback.commit();
        revisionRollback.commit();
        return true;
    }

    void Equipment::restoreWorn( const vector<EquipmentSlot>& listWorn, Inventory& inventory )
    {
        vector<EquipmentSlot> listRestored = _listSlot;
        for ( EquipmentSlot& slot : listRestored )
        {
            slot._item        = InventorySlot{};
            slot._bSuppressed = SW_FALSE;
        }
        vector<InventorySlot> listRemoved;
        for ( const EquipmentSlot& worn : listWorn )
        {
            const optional<int32> foundSlot    = findSlotIndex( worn._name );
            const ItemDef*        pDef         = _pCatalog->find( worn._item._itemID );
            EquipmentSlot*        pTarget      = foundSlot.has_value() ? &listRestored[static_cast<size_t>( *foundSlot )] : nullptr;
            const bool            bSlotAccepts = pTarget != nullptr && pDef != nullptr && pDef->_equipSlot == pTarget->_accept;
            const bool            bExcluded    = bSlotAccepts && isExcludedByWorn( worn._item._itemID, listRestored, *foundSlot );
            const bool            bFits        = bSlotAccepts && bExcluded == false;
            if ( bFits == false || pTarget->_item.isEmpty() == false )
            {
                listRemoved.push_back( worn._item );
            }
            else
            {
                pTarget->_item        = worn._item;
                pTarget->_item._count = 1; // `equip` 과 같다 — 칸에는 하나만 낀다
            }
        }
        (void)settleConditions( listRestored, false, listRemoved ); // 불러오기는 거부할 수 없다 — 거부 정책인 아이템도 숨김으로 둔다
        for ( const InventorySlot& removed : listRemoved )
        {
            SW_LOG_WARNING_ID( "Equipment.SavedItemNotWorn", "Saved '%#' cannot be worn now - it goes to the bag", removed._itemID.c_str() );
            inventory.addStackOrOverflow( removed );
        }
        commitSlots( std::move( listRestored ) );
    }

    void Equipment::serializeWorn( StateIO& io, vector<EquipmentSlot>& outListWorn ) const
    {
        outListWorn.clear();
        if ( io.isWriting() )
        {
            for ( const EquipmentSlot& slot : _listSlot )
            {
                if ( slot._item.isEmpty() == false )
                    outListWorn.push_back( slot );
            }
        }
        io.list( outListWorn, []( StateIO& slotIO, EquipmentSlot& slot )
        {
            slotIO.value( slot._name );
            Inventory::serializeSlot( slotIO, slot._item );
        } );
    }

    bool Equipment::setEquippedInstance( const hashed_string& slot, const InventorySlot& item )
    {
        const optional<int32> foundSlot = findSlotIndex( slot );
        if ( foundSlot.has_value() == false || _listSlot[static_cast<size_t>( *foundSlot )]._item.isEmpty() )
            return false;
        const int32           slotIndex = *foundSlot;
        vector<EquipmentSlot> listTrial = _listSlot;
        listTrial[static_cast<size_t>( slotIndex )]._item.copyInstanceState( item );
        commitSlots( std::move( listTrial ) );
        return true;
    }

    bool Equipment::destroyEquipped( const hashed_string& slot, Inventory& inventory )
    {
        const optional<int32> foundSlot = findSlotIndex( slot );
        if ( foundSlot.has_value() == false || _listSlot[static_cast<size_t>( *foundSlot )]._item.isEmpty() )
            return false;
        vector<EquipmentSlot> listTrial = _listSlot;
        EquipmentSlot&        target    = listTrial[static_cast<size_t>( *foundSlot )];
        target._item                    = InventorySlot{};
        target._bSuppressed             = SW_FALSE;
        vector<InventorySlot> listRemoved;
        (void)settleConditions( listTrial, false, listRemoved ); // 파괴는 거부할 수 없다
        for ( const InventorySlot& removed : listRemoved )
        {
            inventory.addStackOrOverflow( removed );
        }
        commitSlots( std::move( listTrial ) );
        return true;
    }

    void Equipment::collectWornEffects( vector<EquipmentWornEffect>& outListEffect ) const
    {
        outListEffect.clear();
        const auto appendEffects = [&outListEffect]( const ItemDef& def, const hashed_string& source )
        {
            for ( const CatalogKey<AbilityEffectDef>& effect : def._listWornEffect )
            {
                outListEffect.push_back( EquipmentWornEffect{ effect.key(), source } );
            }
        };
        for ( const EquipmentSlot& equipSlot : _listSlot )
        {
            const ItemDef* pDef = findStatDef( equipSlot );
            if ( pDef == nullptr )
                continue;
            appendEffects( *pDef, equipSlot._name );
            for ( size_t socket = 0; socket < equipSlot._item._listSocketed.size(); ++socket )
            {
                const ItemDef* pSocketed = _pCatalog->find( equipSlot._item._listSocketed[socket]._itemID );
                if ( pSocketed == nullptr )
                    continue;
                StringBuilder<constant::buffer::kMax128> source;
                source.appendFormat( "%#/%#", equipSlot._name.c_str(), static_cast<uint32>( socket ) );
                appendEffects( *pSocketed, hashed_string( source.c_str() ) );
            }
        }
        if ( _pSetLookup != nullptr )
            _pSetLookup->collectBonusEffects( _listSlot, _pCharacter != nullptr ? _pCharacter->_bodyType : hashed_string{}, *_pCatalog, outListEffect );
    }

    int32 Equipment::countWornTag( const vector<EquipmentSlot>& listSlot, const ItemCatalog& catalog, TagID tag )
    {
        return ContainerUtil::countIf( listSlot, [&catalog, tag]( const EquipmentSlot& slot )
        {
            const bool     bWorn = slot._item.isEmpty() == false && slot._bSuppressed == SW_FALSE;
            const ItemDef* pDef  = bWorn ? catalog.find( slot._item._itemID ) : nullptr;
            return pDef != nullptr && pDef->hasTagUnder( tag );
        } );
    }

    const InventorySlot* Equipment::findEquipped( const hashed_string& slot ) const
    {
        const optional<int32> slotIndex = findSlotIndex( slot );
        if ( slotIndex.has_value() == false )
            return nullptr;
        const EquipmentSlot& equipSlot = _listSlot[static_cast<size_t>( *slotIndex )];
        return equipSlot._item.isEmpty() ? nullptr : &equipSlot._item;
    }

    bool Equipment::isSuppressed( const hashed_string& slot ) const
    {
        const optional<int32> slotIndex = findSlotIndex( slot );
        return slotIndex.has_value() && _listSlot[static_cast<size_t>( *slotIndex )]._bSuppressed == SW_TRUE;
    }

    template <typename BlockVisitor, typename ValueVisitor>
    void Equipment::forEachStatSource( BlockVisitor&& visitBlock, ValueVisitor&& visitValue ) const
    {
        for ( const EquipmentSlot& equipSlot : _listSlot )
        {
            const ItemDef* pDef = findStatDef( equipSlot );
            if ( pDef == nullptr )
                continue;
            visitBlock( pDef->_stats );
            const EnhanceLevelDef* pLevel = _pCatalog->findEnhanceLevel( *pDef, equipSlot._item._enhanceLevel );
            if ( pLevel != nullptr )
                visitBlock( pLevel->_stats );
            for ( const RolledOption& option : equipSlot._item._listRoll )
            {
                visitValue( option._id, static_cast<float32>( option._value ) );
            }
        }
    }

    void Equipment::computeStats( StatBlock& outStats ) const
    {
        outStats.clear();
        forEachStatSource( [&outStats]( const StatBlock& stats )
        { outStats.merge( stats ); },
                           [&outStats]( const hashed_string& id, float32 value )
        { outStats.addValue( id, value ); } );
    }

    float32 Equipment::sumStat( const hashed_string& name ) const
    {
        float32 total = 0.0f;
        forEachStatSource( [&name, &total]( const StatBlock& stats )
        { total += stats.getValue( name ); },
                           [&name, &total]( const hashed_string& id, float32 value )
        {
            if ( id == name )
                total += value;
        } );
        return total;
    }

    const ItemDef* Equipment::findStatDef( const EquipmentSlot& slot ) const
    {
        if ( slot._item.isEmpty() || slot._bSuppressed == SW_TRUE )
            return nullptr;
        return _pCatalog->find( slot._item._itemID );
    }
} // namespace sw
