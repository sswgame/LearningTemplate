#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct InventoryInternal
        {
            static constexpr uint32 kValueStateMinBytes = 24; ///< 꾸미기 값 하나 — 이름 두 개(8) + 숫자 네 개(16)
        };
    } // namespace

    Inventory::Inventory()
        : _listSlot{}
        , _listOverflow{}
        , _pCatalog{ nullptr }
        , _maxWeight{ 0.0f }
        , _revision{ 0 }
    {
    }

    bool Inventory::initialize( const ItemCatalog& catalog, int32 slotCount, float32 maxWeight )
    {
        if ( slotCount < 0 || maxWeight < 0.0f )
        {
            SW_LOG_ERROR_ID( "Inventory.NegativeLimit", "Inventory: refused %# slots and max weight %# - neither may be negative", slotCount, maxWeight );
            return false;
        }
        _pCatalog = &catalog;
        _listSlot.assign( static_cast<size_t>( slotCount ), InventorySlot{} );
        _listOverflow.clear();
        _maxWeight = maxWeight;
        ++_revision;
        return true;
    }

    void Inventory::resize( int32 slotCount, vector<InventorySlot>& outListOverflow )
    {
        outListOverflow.clear();
        const size_t newCount = static_cast<size_t>( MathUtil::max( 0, slotCount ) );
        if ( newCount < _listSlot.size() )
        {
            // 줄어드는 슬롯의 아이템은 남는 빈 슬롯으로 먼저 옮긴다.
            vector<InventorySlot> listCut( _listSlot.begin() + static_cast<ptrdiff_t>( newCount ), _listSlot.end() );
            _listSlot.resize( newCount );
            for ( const InventorySlot& stack : listCut )
            {
                if ( stack.isEmpty() == false && placeInEmptySlot( stack ) == false )
                    outListOverflow.push_back( stack );
            }
        }
        _listSlot.resize( newCount );
        ++_revision;
    }

    bool Inventory::placeInEmptySlot( const InventorySlot& stack )
    {
        for ( InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() )
            {
                slot = stack;
                return true;
            }
        }
        return false;
    }

    int32 Inventory::moveOverflowToSlots()
    {
        int32 reclaimed = 0;
        for ( size_t index = 0; index < _listOverflow.size(); )
        {
            if ( placeInEmptySlot( _listOverflow[index] ) == false )
                break; // 빈 슬롯이 없다 — 남은 것은 다음에
            _listOverflow.erase( _listOverflow.begin() + static_cast<ptrdiff_t>( index ) );
            ++reclaimed;
        }
        if ( reclaimed > 0 )
            ++_revision;
        return reclaimed;
    }

    InventorySlot Inventory::takeOverflow( const int32 index )
    {
        if ( index < 0 || index >= static_cast<int32>( _listOverflow.size() ) )
            return InventorySlot{};
        InventorySlot taken = std::move( _listOverflow[static_cast<size_t>( index )] );
        _listOverflow.erase( _listOverflow.begin() + index );
        ++_revision;
        return taken;
    }

    bool Inventory::setMaxWeight( float32 maxWeight )
    {
        if ( maxWeight < 0.0f )
        {
            SW_LOG_ERROR_ID( "Inventory.NegativeLimit", "Inventory: refused max weight %# - it must not be negative", maxWeight );
            return false;
        }
        _maxWeight = maxWeight;
        ++_revision;
        return true;
    }

    float32 Inventory::getItemWeight( const hashed_string& itemID ) const
    {
        const ItemDef* pDef = _pCatalog != nullptr ? _pCatalog->find( itemID ) : nullptr;
        return pDef != nullptr ? pDef->_weight : 0.0f;
    }

    int32 Inventory::computeWeightRoom( const hashed_string& itemID, int32 count ) const
    {
        const float32 weight = getItemWeight( itemID );
        if ( _maxWeight <= 0.0f || weight <= 0.0f )
            return count;
        const float32 room = _maxWeight - computeWeight();
        return MathUtil::clamp( static_cast<int32>( ( room + MathUtil::kLooseEpsilon ) / weight ), 0, count );
    }

    int32 Inventory::addItem( const hashed_string& itemID, int32 count )
    {
        if ( itemID.empty() || count <= 0 )
            return 0;
        const ItemDef* pDef     = _pCatalog != nullptr ? _pCatalog->find( itemID ) : nullptr;
        const int32    maxStack = pDef != nullptr ? pDef->_maxStack : 1;
        int32          left     = computeWeightRoom( itemID, count );
        const int32    wanted   = left;
        for ( InventorySlot& slot : _listSlot )
        {
            if ( left <= 0 )
                break;
            const bool bSkipStack = slot.isEmpty() || slot._itemID != itemID || slot._count >= maxStack || slot.hasInstanceState();
            if ( bSkipStack )
                continue;
            const int32 moved = MathUtil::min( left, maxStack - slot._count );
            slot._count += moved;
            left -= moved;
        }
        for ( InventorySlot& slot : _listSlot )
        {
            if ( left <= 0 )
                break;
            if ( slot.isEmpty() == false )
                continue;
            const int32 moved = MathUtil::min( left, maxStack );
            slot._itemID      = itemID;
            slot._count       = moved;
            slot._durability  = pDef != nullptr ? pDef->_maxDurability : 0.0f;
            left -= moved;
        }
        const int32 added = wanted - left;
        if ( added > 0 )
            ++_revision;
        return added;
    }

    bool Inventory::addStack( const InventorySlot& stack )
    {
        if ( stack.isEmpty() )
            return true;
        const ItemDef* pDef          = _pCatalog != nullptr ? _pCatalog->find( stack._itemID ) : nullptr;
        const bool     bNoDurability = pDef == nullptr || pDef->_maxDurability <= 0.0f;
        if ( bNoDurability && stack.hasInstanceState() == false )
        {
            if ( hasRoomFor( stack._itemID, stack._count ) == false )
                return false;
            return addItem( stack._itemID, stack._count ) == stack._count;
        }
        // 닳는 아이템과 인스턴스 상태가 있는 아이템은 그 상태를 유지한 채 빈 슬롯에만 넣는다(같은 id 의 다른 칸과 겹치지 않는다). 모두 들어갈 때만 넣는다.
        const int32 maxStack    = MathUtil::max( 1, pDef != nullptr ? pDef->_maxStack : 1 );
        const int32 neededSlots = stack._count / maxStack + ( stack._count % maxStack != 0 ? 1 : 0 );
        if ( computeWeightRoom( stack._itemID, stack._count ) < stack._count || countEmptySlots() < neededSlots )
            return false;
        int32 left = stack._count;
        for ( InventorySlot& slot : _listSlot )
        {
            if ( left <= 0 )
                break;
            if ( slot.isEmpty() == false )
                continue;
            slot        = stack;
            slot._count = MathUtil::min( left, maxStack );
            left -= slot._count;
        }
        ++_revision;
        return true;
    }

    void Inventory::addStackOrOverflow( const InventorySlot& stack )
    {
        if ( addStack( stack ) )
            return;
        _listOverflow.push_back( stack );
        ++_revision;
    }

    bool Inventory::consumeItem( const hashed_string& itemID, int32 count )
    {
        vector<InventorySlot> listTaken;
        return takeItem( itemID, count, listTaken );
    }

    bool Inventory::takeItem( const hashed_string& itemID, int32 count, vector<InventorySlot>& outListTaken )
    {
        if ( count <= 0 )
            return true;
        if ( getItemCount( itemID ) < count )
            return false;
        int32 left = count;
        for ( size_t index = _listSlot.size(); index > 0 && left > 0; --index )
        {
            InventorySlot& slot = _listSlot[index - 1];
            if ( slot.isEmpty() || slot._itemID != itemID )
                continue;
            const int32   moved = MathUtil::min( left, slot._count );
            InventorySlot piece = slot;
            piece._count        = moved;
            outListTaken.push_back( std::move( piece ) );
            slot._count -= moved;
            left -= moved;
            if ( slot.isEmpty() )
                slot = InventorySlot{};
        }
        ++_revision;
        return true;
    }

    InventorySlot Inventory::takeFromSlot( int32 slot, int32 count )
    {
        const bool bInvalidTakeRequest = isValidSlot( slot ) == false || count <= 0 || _listSlot[static_cast<size_t>( slot )].isEmpty();
        if ( bInvalidTakeRequest )
            return InventorySlot{};
        InventorySlot& source = _listSlot[static_cast<size_t>( slot )];
        InventorySlot  taken  = source;
        taken._count          = MathUtil::min( count, source._count );
        source._count -= taken._count;
        if ( source.isEmpty() )
            source = InventorySlot{};
        ++_revision;
        return taken;
    }

    bool Inventory::moveSlot( int32 fromSlot, int32 toSlot )
    {
        const bool bInvalidMoveRequest = isValidSlot( fromSlot ) == false || isValidSlot( toSlot ) == false || fromSlot == toSlot;
        if ( bInvalidMoveRequest )
            return false;
        InventorySlot& source = _listSlot[static_cast<size_t>( fromSlot )];
        InventorySlot& target = _listSlot[static_cast<size_t>( toSlot )];
        if ( source.isEmpty() )
            return false;
        const int32 maxStack         = _pCatalog != nullptr ? _pCatalog->getMaxStack( source._itemID ) : 1;
        const bool  bStackIntoTarget = target.isEmpty() == false && target._itemID == source._itemID && maxStack > 1 && source.hasInstanceState() == false && target.hasInstanceState() == false;
        if ( bStackIntoTarget )
        {
            const int32 moved = MathUtil::min( source._count, maxStack - target._count );
            if ( moved <= 0 )
                return false;
            target._count += moved;
            source._count -= moved;
            if ( source.isEmpty() )
                source = InventorySlot{};
        }
        else
        {
            std::swap( source, target );
        }
        ++_revision;
        return true;
    }

    optional<int32> Inventory::splitSlot( int32 slot, int32 count )
    {
        const bool bInvalidSplitRequest = isValidSlot( slot ) == false || count <= 0 || _listSlot[static_cast<size_t>( slot )]._count <= count;
        if ( bInvalidSplitRequest )
            return nullopt;
        for ( size_t index = 0; index < _listSlot.size(); ++index )
        {
            if ( _listSlot[index].isEmpty() )
            {
                _listSlot[index]        = _listSlot[static_cast<size_t>( slot )];
                _listSlot[index]._count = count;
                _listSlot[static_cast<size_t>( slot )]._count -= count;
                ++_revision;
                return static_cast<int32>( index );
            }
        }
        return nullopt;
    }

    void Inventory::sortSlots()
    {
        // 먼저 겹칠 수 있는 것을 합친다.
        vector<InventorySlot> listStack;
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() )
                continue;
            const int32 maxStack = _pCatalog != nullptr ? _pCatalog->getMaxStack( slot._itemID ) : 1;
            int32       left     = slot._count;
            for ( InventorySlot& merged : listStack )
            {
                const bool bMergeIntoStack =
                    left > 0 && maxStack > 1 && merged._itemID == slot._itemID && merged._count < maxStack && slot.hasInstanceState() == false && merged.hasInstanceState() == false;
                if ( bMergeIntoStack )
                {
                    const int32 moved = MathUtil::min( left, maxStack - merged._count );
                    merged._count += moved;
                    left -= moved;
                }
            }
            if ( left > 0 )
            {
                InventorySlot rest = slot;
                rest._count        = left;
                listStack.push_back( rest );
            }
        }
        const ItemCatalog* pCatalog = _pCatalog;
        VectorUtil::sort<SortStability::Stable>( listStack, [pCatalog]( const InventorySlot& lhs, const InventorySlot& rhs )
        {
            const ItemDef*    pLhs        = pCatalog != nullptr ? pCatalog->find( lhs._itemID ) : nullptr;
            const ItemDef*    pRhs        = pCatalog != nullptr ? pCatalog->find( rhs._itemID ) : nullptr;
            const string_view lhsCategory = pLhs != nullptr ? string_view( pLhs->_category.c_str() ) : string_view();
            const string_view rhsCategory = pRhs != nullptr ? string_view( pRhs->_category.c_str() ) : string_view();
            if ( lhsCategory != rhsCategory )
                return lhsCategory < rhsCategory;
            const int32 lhsRarity = pLhs != nullptr ? pLhs->_rarity : 0;
            const int32 rhsRarity = pRhs != nullptr ? pRhs->_rarity : 0;
            if ( lhsRarity != rhsRarity )
                return lhsRarity > rhsRarity;
            return string_view( lhs._itemID.c_str() ) < string_view( rhs._itemID.c_str() );
        } );
        for ( size_t index = 0; index < _listSlot.size(); ++index )
        {
            _listSlot[index] = index < listStack.size() ? listStack[index] : InventorySlot{};
        }
        ++_revision;
    }

    bool Inventory::reduceSlotDurability( int32 slot, float32 amount )
    {
        if ( isValidSlot( slot ) == false || amount <= 0.0f )
            return false;
        InventorySlot& stack = _listSlot[static_cast<size_t>( slot )];
        if ( stack.isEmpty() || stack._durability <= 0.0f )
            return false;
        const bool bDepleted = DepletingValue::take( stack._durability, amount )._bDepleted == SW_TRUE;
        ++_revision;
        if ( bDepleted == false )
            return false;
        stack = InventorySlot{};
        return true;
    }

    void Inventory::clear()
    {
        for ( InventorySlot& slot : _listSlot )
        {
            slot = InventorySlot{};
        }
        _listOverflow.clear();
        ++_revision;
    }

    int32 Inventory::getItemCount( const hashed_string& itemID ) const
    {
        int32 count = 0;
        for ( const InventorySlot& slot : _listSlot )
        {
            count += slot.isEmpty() == false && slot._itemID == itemID ? slot._count : 0;
        }
        return count;
    }

    bool Inventory::hasItems( const ItemStackList& items ) const
    {
        for ( const auto& item : items.getItems() )
        {
            if ( getItemCount( item._itemID ) < item._count )
                return false;
        }
        return true;
    }

    bool Inventory::hasRoomFor( const hashed_string& itemID, int32 count ) const
    {
        if ( computeWeightRoom( itemID, count ) < count )
            return false;
        const int32 maxStack = _pCatalog != nullptr ? _pCatalog->getMaxStack( itemID ) : 1;
        int32       room     = 0;
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() )
                room += maxStack;
            else if ( slot._itemID == itemID && slot.hasInstanceState() == false ) // `addItem` 이 쌓는 칸만 센다
                room += MathUtil::max( 0, maxStack - slot._count );
            if ( room >= count )
                return true;
        }
        return room >= count;
    }

    optional<int32> Inventory::findFirstSlot( const hashed_string& itemID ) const
    {
        for ( size_t index = 0; index < _listSlot.size(); ++index )
        {
            if ( _listSlot[index].isEmpty() == false && _listSlot[index]._itemID == itemID )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    int32 Inventory::countEmptySlots() const
    {
        int32 count = 0;
        for ( const InventorySlot& slot : _listSlot )
        {
            count += slot.isEmpty() ? 1 : 0;
        }
        return count;
    }

    float32 Inventory::computeWeight() const
    {
        float32 weight = 0.0f;
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() == false )
                weight += getItemWeight( slot._itemID ) * static_cast<float32>( slot._count );
        }
        return weight;
    }

    void Inventory::fillItemStackList( ItemStackList& outItems ) const
    {
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() == false )
                outItems.addItem( slot._itemID, slot._count );
        }
    }

    void Inventory::serializeState( StateIO& io )
    {
        io.value( _maxWeight );
        io.check( 0.0f <= _maxWeight );
        io.list( _listOverflow, kSlotStateMinBytes, [&io]( InventorySlot& stack )
        { serializeSlot( io, stack ); } );
        if ( io.isOk() == false )
            return;
        // 슬롯 수는 설정(가방 크기)이 정한다 — 세이브는 저장한 수를 싣고, 읽을 때 지금 수에 맞춘다(설정을 바꾼 패치 뒤에도 아이템을 잃지 않는다, 감사 A-6).
        vector<InventorySlot>  listSaved;
        vector<InventorySlot>& listSlot = io.isWriting() ? _listSlot : listSaved;
        io.list( listSlot, kSlotStateMinBytes, [&io]( InventorySlot& slot )
        { serializeSlot( io, slot ); } );
        if ( io.isWriting() || io.isOk() == false )
            return;
        const size_t slotCount = _listSlot.size();
        _listSlot.assign( slotCount, InventorySlot{} );
        vector<InventorySlot> listCut;
        for ( size_t index = 0; index < listSaved.size(); ++index )
        {
            if ( index < slotCount )
                _listSlot[index] = std::move( listSaved[index] );
            else if ( listSaved[index].isEmpty() == false )
                listCut.push_back( std::move( listSaved[index] ) );
        }
        for ( InventorySlot& stack : listCut )
        {
            if ( placeInEmptySlot( stack ) == false )
                _listOverflow.push_back( std::move( stack ) );
        }
        ++_revision;
    }

    bool Inventory::setSlotCustomization( int32 slot, const CustomizationValueSet& values )
    {
        const bool bFilledSlot = isValidSlot( slot ) && _listSlot[static_cast<size_t>( slot )].isEmpty() == false;
        if ( bFilledSlot == false || _listSlot[static_cast<size_t>( slot )].setCustomization( values ) == false )
            return false;
        ++_revision;
        return true;
    }

    void Inventory::serializeSlot( StateIO& io, InventorySlot& inoutSlot ) // 슬롯마다 이름(4) + 개수, 내구도, 피해(12) + 꾸미기 판(4) + 꾸미기 수, 부품 수(8)
    {
        InventorySlot& slot = inoutSlot;
        {
            if ( io.isReading() )
                slot = InventorySlot{};
            io.value( slot._itemID );
            io.value( slot._count );
            io.value( slot._durability );
            io.value( slot._damage );
            CustomizationValueSet values        = slot.getCustomization();
            uint32                schemaVersion = values.getSchemaVersion().value_or( 0 ); // 값이 있으면 늘 찍혀 있다(`InventorySlot::setCustomization`) — 빈 집합의 판은 뜻이 없다
            io.value( schemaVersion );
            uint32 valueCount = static_cast<uint32>( values.getValues().size() );
            io.count( InventoryInternal::kValueStateMinBytes, valueCount );
            for ( uint32 valueIndex = 0; valueIndex < valueCount && io.isOk(); ++valueIndex )
            {
                CustomizationValue value = io.isWriting() ? values.getValues()[valueIndex] : CustomizationValue{};
                io.value( value._parameter );
                io.value( value._option );
                io.value( value._number );
                if ( io.isReading() )
                    values.setValue( value );
            }
            io.list( slot._listDetachedPart );
            if ( io.isReading() )
            {
                if ( values.isEmpty() == false )
                    values.setSchemaVersion( schemaVersion );
                (void)io.check( slot.setCustomization( values ) );
            }
            (void)io.check( 0 <= slot._count && ( slot._count == 0 || slot._itemID.empty() == false ) );
        }
    }

} // namespace sw
