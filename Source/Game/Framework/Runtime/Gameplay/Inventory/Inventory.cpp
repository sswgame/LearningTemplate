#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryRules.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct InventoryInternal
        {
            static constexpr uint32 kValueStateMinBytes    = 24; ///< 꾸미기 값 하나 — 이름 두 개(8) + 숫자 네 개(16)
            static constexpr uint32 kOptionStateMinBytes   = 8;  ///< 부옵션 하나 — 이름(4) + 값(4)
            static constexpr uint32 kSocketedStateMinBytes = 8;  ///< 끼운 것 하나 — 이름(4) + 품질(4)

            /** @brief `Inventory::removeStack` · `countRemovable` 이 칸과 견주는 조각입니다. */
            struct StackKey
            {
                InventorySlot _wanted{};
                bool          _bStackable{ false }; ///< 겹치는 조각(닳지 않고 개체 상태가 없다)

                /** @brief 칸 @p slot 이 이 조각으로 덜어 낼 칸이면 true 입니다. */
                bool matches( const InventorySlot& slot )
                {
                    // 겹침 키가 같은 칸(`isStackOf` — 같은 품질, 개체 상태 없음)에서만 뺀다. 다른 품질을 빼면 되돌린 뒤 품질이 바뀌고, 개체 상태가 있는 칸을 빼면 그 상태가 사라진다
                    if ( _bStackable )
                        return slot.isStackOf( _wanted._itemID, _wanted._quality );
                    _wanted._count = slot._count; // 수는 견주지 않는다
                    return slot.isSameContent( _wanted );
                }
            };

            static StackKey makeStackKey( const ItemCatalog& catalog, const InventorySlot& stack )
            {
                const ItemDef* const pDef          = catalog.find( stack._itemID );
                const bool           bNoDurability = pDef == nullptr || pDef->_maxDurability <= 0.0f;
                StackKey             key{ stack, bNoDurability && stack.hasInstanceState() == false };
                // `addStack` 이 칸에 둔 꼴과 견준다: 내구도 0 으로 온 새 조각은 최대치로 들어갔고, 수는 칸마다 나뉘었다
                if ( bNoDurability == false && stack._durability <= 0.0f )
                    key._wanted._durability = pDef->_maxDurability;
                return key;
            }
        };
    } // namespace

    Inventory::Inventory( const ItemCatalog& catalog, int32 slotCount, float32 maxWeight )
        : _listSlot{}
        , _listOverflow{}
        , _listServerWear{}
        , _pCatalog{ &catalog }
        , _maxWeight{ maxWeight }
        , _overloadRatio{ 1.0f }
        , _revision{ 1 }
        , _identity{}
        , _bSlotLimit{ SW_TRUE }
        , _bWeightLimit{ SW_TRUE }
        , _bDurability{ SW_TRUE }
    {
        // 슬롯 수 · 최대 무게는 데이터 칸의 범위(`PROPERTY( Min )`)가 거른다. 음수는 부르는 쪽의 결함이라 조용히 0 으로 맞추지 않고 멈춘다.
        if ( slotCount < 0 || maxWeight < 0.0f )
        {
            SW_LOG_ERROR_ID( "Inventory.NegativeLimit", "Inventory: refused %# slots and max weight %# - neither may be negative", slotCount, maxWeight );
            ::sw::internal::LowLevelReportUtil::reportContractViolation( SW_FUNCTION_SIGNATURE );
        }
        _listSlot.assign( static_cast<size_t>( slotCount ), InventorySlot{} );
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
        if ( _bSlotLimit == SW_TRUE )
            return false;
        _listSlot.push_back( stack );
        return true;
    }

    void Inventory::fitSlots( vector<InventorySlot>& listSource, size_t slotCount )
    {
        _listSlot.assign( slotCount, InventorySlot{} );
        vector<InventorySlot> listCut;
        for ( size_t index = 0; index < listSource.size(); ++index )
        {
            if ( index < slotCount )
                _listSlot[index] = std::move( listSource[index] );
            else if ( listSource[index].isEmpty() == false )
                listCut.push_back( std::move( listSource[index] ) );
        }
        for ( InventorySlot& stack : listCut )
        {
            if ( placeInEmptySlot( stack ) == false )
                _listOverflow.push_back( std::move( stack ) );
        }
    }

    bool Inventory::resize( int32 slotCount )
    {
        if ( slotCount < 0 )
            return false;
        if ( _bSlotLimit == SW_FALSE || slotCount == getSlotCount() )
            return true;
        vector<InventorySlot> listPrevious = std::move( _listSlot );
        fitSlots( listPrevious, static_cast<size_t>( slotCount ) );
        ++_revision;
        (void)moveOverflowToSlots();
        return true;
    }

    void Inventory::applyRules( const InventoryRules& rules )
    {
        const uint8 bSlotLimit   = rules._bSlotLimit ? SW_TRUE : SW_FALSE;
        const uint8 bWeightLimit = rules._bWeightLimit ? SW_TRUE : SW_FALSE;
        const uint8 bDurability  = rules._bDurability ? SW_TRUE : SW_FALSE;
        const bool  bSameFlags   = bSlotLimit == _bSlotLimit && bWeightLimit == _bWeightLimit && bDurability == _bDurability;
        if ( bSameFlags == false || rules._overloadRatio != _overloadRatio )
        {
            _bSlotLimit    = bSlotLimit;
            _bWeightLimit  = bWeightLimit;
            _bDurability   = bDurability;
            _overloadRatio = rules._overloadRatio;
            ++_revision;
        }
        if ( _listOverflow.empty() == false )
            (void)moveOverflowToSlots();
    }

    int32 Inventory::moveOverflowToSlots()
    {
        size_t movedCount = 0;
        while ( movedCount < _listOverflow.size() && placeInEmptySlot( _listOverflow[movedCount] ) ) // 빈 슬롯이 없으면 멈춘다 — 남은 것은 다음에
        {
            ++movedCount;
        }
        if ( movedCount > 0 )
        {
            _listOverflow.erase( _listOverflow.begin(), _listOverflow.begin() + static_cast<ptrdiff_t>( movedCount ) ); // 옮긴 앞쪽을 한 번에 지운다
            ++_revision;
        }
        return static_cast<int32>( movedCount );
    }

    InventorySlot Inventory::takeOverflow( const int32 index )
    {
        if ( VectorUtil::isValidIndex( _listOverflow, index ) == false )
            return InventorySlot{};
        InventorySlot taken = std::move( _listOverflow[static_cast<size_t>( index )] );
        VectorUtil::removeAt( _listOverflow, static_cast<size_t>( index ) );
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
        const ItemDef* pDef = _pCatalog->find( itemID );
        return pDef != nullptr ? pDef->_weight : 0.0f;
    }

    int32 Inventory::computeWeightRoom( const hashed_string& itemID, int32 count ) const
    {
        const float32 weight   = getItemWeight( itemID );
        const bool    bLimited = _bWeightLimit == SW_TRUE && _maxWeight > 0.0f;
        if ( bLimited == false || weight <= 0.0f )
            return count;
        const float32 room = _maxWeight * _overloadRatio - computeWeight();
        return MathUtil::clamp( static_cast<int32>( ( room + MathUtil::kLooseEpsilon ) / weight ), 0, count );
    }

    int32 Inventory::addItem( const hashed_string& itemID, int32 count, int32 quality )
    {
        const bool bNothingToAdd = itemID.empty() || count <= 0;
        if ( bNothingToAdd || quality < 0 )
            return 0;
        const ItemDef* pDef     = _pCatalog->find( itemID );
        const int32    maxStack = pDef != nullptr ? pDef->_maxStack : 1;
        int32          left     = computeWeightRoom( itemID, count );
        const int32    wanted   = left;
        for ( InventorySlot& slot : _listSlot )
        {
            if ( left <= 0 )
                break;
            const bool bSkipStack = slot.isEmpty() || slot._count >= maxStack || slot.isStackOf( itemID, quality ) == false;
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
            slot._quality     = quality;
            slot._durability  = pDef != nullptr ? pDef->_maxDurability : 0.0f;
            left -= moved;
        }
        while ( left > 0 && _bSlotLimit == SW_FALSE )
        {
            InventorySlot slot{};
            slot._itemID     = itemID;
            slot._count      = MathUtil::min( left, MathUtil::max( 1, maxStack ) );
            slot._quality    = quality;
            slot._durability = pDef != nullptr ? pDef->_maxDurability : 0.0f;
            left -= slot._count;
            _listSlot.push_back( std::move( slot ) );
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
        const ItemDef* pDef          = _pCatalog->find( stack._itemID );
        const bool     bNoDurability = pDef == nullptr || pDef->_maxDurability <= 0.0f;
        if ( bNoDurability && stack.hasInstanceState() == false )
        {
            if ( hasRoomFor( stack._itemID, stack._count, stack._quality ) == false )
                return false;
            return addItem( stack._itemID, stack._count, stack._quality ) == stack._count;
        }
        // 닳는 아이템과 인스턴스 상태가 있는 아이템은 그 상태를 유지한 채 빈 슬롯에만 넣는다(같은 id 의 다른 칸과 겹치지 않는다). 모두 들어갈 때만 넣는다.
        const int32 maxStack    = MathUtil::max( 1, pDef != nullptr ? pDef->_maxStack : 1 );
        const int32 neededSlots = stack._count / maxStack + ( stack._count % maxStack != 0 ? 1 : 0 );
        const bool  bNoSlotRoom = _bSlotLimit == SW_TRUE && countEmptySlots() < neededSlots;
        if ( computeWeightRoom( stack._itemID, stack._count ) < stack._count || bNoSlotRoom )
            return false;
        // 내구도가 0 인 조각은 아이템 id · 수만 적어 새로 만든 것이다(다 닳은 칸은 `reduceSlotDurability` 가 지운다) — `addItem` 처럼 최대치로 넣는다. 서버 개체의 0 은 원장이 적은 다 닳은 상태다.
        const bool bFreshDurable = bNoDurability == false && stack._durability <= 0.0f && stack.isServerItem() == false;
        int32      left          = stack._count;
        for ( InventorySlot& slot : _listSlot )
        {
            if ( left <= 0 )
                break;
            if ( slot.isEmpty() == false )
                continue;
            slot        = stack;
            slot._count = MathUtil::min( left, maxStack );
            if ( bFreshDurable )
                slot._durability = pDef->_maxDurability;
            left -= slot._count;
        }
        while ( left > 0 && _bSlotLimit == SW_FALSE )
        {
            InventorySlot slot = stack;
            slot._count        = MathUtil::min( left, maxStack );
            if ( bFreshDurable )
                slot._durability = pDef->_maxDurability;
            left -= slot._count;
            _listSlot.push_back( std::move( slot ) );
        }
        ++_revision;
        return true;
    }

    bool Inventory::addStacks( const vector<InventorySlot>& listStack )
    {
        ScopedRollback<Inventory> rollback{ *this };
        if ( addStacks( listStack, rollback ) == false )
            return false;
        rollback.commit();
        return true;
    }

    bool Inventory::addStacks( const vector<InventorySlot>& listStack, const ScopedRollback<Inventory>& /*outerRollback*/ )
    {
        for ( const InventorySlot& stack : listStack )
        {
            if ( addStack( stack ) == false )
                return false;
        }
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
        if ( count <= 0 )
            return true;
        return takeMatching(
            count, [&itemID]( const InventorySlot& slot )
        { return slot.isLocalItem( itemID ); }, nullptr, TakeOrder::LowestQualityFirst );
    }

    bool Inventory::takeItem( const hashed_string& itemID, int32 count, vector<InventorySlot>& outListTaken )
    {
        if ( count <= 0 )
            return true;
        return takeMatching(
            count, [&itemID]( const InventorySlot& slot )
        { return slot.isLocalItem( itemID ); }, &outListTaken, TakeOrder::BackFirst );
    }

    bool Inventory::removeStack( const InventorySlot& stack )
    {
        if ( stack.isEmpty() )
            return true;
        if ( stack.isServerItem() )
            return false;
        InventoryInternal::StackKey key = InventoryInternal::makeStackKey( *_pCatalog, stack );
        return takeMatching(
            stack._count, [&key]( const InventorySlot& slot )
        { return key.matches( slot ); }, nullptr, TakeOrder::BackFirst );
    }

    int32 Inventory::countRemovable( const InventorySlot& stack ) const
    {
        if ( stack.isServerItem() )
            return 0;
        InventoryInternal::StackKey key   = InventoryInternal::makeStackKey( *_pCatalog, stack );
        int32                       count = 0;
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() == false && key.matches( slot ) )
                count += slot._count;
        }
        return count;
    }

    template <typename TMatch>
    bool Inventory::takeMatching( int32 count, const TMatch& matches, vector<InventorySlot>* pOutListTaken, TakeOrder order )
    {
        int32 found = 0;
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() == false && matches( slot ) )
                found += slot._count;
        }
        if ( found < count )
            return false;
        int32 left = count;
        while ( left > 0 )
        {
            // 뒤쪽 칸부터 훑어 덜어 낼 칸 하나를 고른다. 낮은 품질 먼저면 더 낮은 품질의 칸이 나올 때만 바꾸므로 같은 품질은 뒤쪽 칸이 먼저다.
            InventorySlot* pSource = nullptr;
            for ( size_t index = _listSlot.size(); index > 0; --index )
            {
                InventorySlot& slot = _listSlot[index - 1];
                if ( slot.isEmpty() || matches( slot ) == false )
                    continue;
                if ( pSource == nullptr || slot._quality < pSource->_quality )
                    pSource = &slot;
                if ( order == TakeOrder::BackFirst )
                    break;
            }
            if ( pSource == nullptr ) // 위에서 수를 셌으니 맞는 칸이 남아 있다 — 조건이 칸을 훑는 사이 바뀌는 결함만 여기 온다
                break;
            const int32 moved = MathUtil::min( left, pSource->_count );
            if ( pOutListTaken != nullptr )
            {
                InventorySlot piece = *pSource;
                piece._count        = moved;
                pOutListTaken->push_back( std::move( piece ) );
            }
            pSource->_count -= moved;
            left -= moved;
            if ( pSource->isEmpty() )
                *pSource = InventorySlot{};
        }
        ++_revision;
        return true;
    }

    InventorySlot Inventory::takeFromSlot( int32 slot, int32 count )
    {
        if ( findFilledSlot( slot ) == nullptr || count <= 0 )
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
        const bool bInvalidMoveRequest = VectorUtil::isValidIndex( _listSlot, fromSlot ) == false || VectorUtil::isValidIndex( _listSlot, toSlot ) == false || fromSlot == toSlot;
        if ( bInvalidMoveRequest )
            return false;
        InventorySlot& source = _listSlot[static_cast<size_t>( fromSlot )];
        InventorySlot& target = _listSlot[static_cast<size_t>( toSlot )];
        if ( source.isEmpty() )
            return false;
        const int32 maxStack         = _pCatalog->getMaxStack( source._itemID );
        const bool  bStackIntoTarget = target.isEmpty() == false && maxStack > 1 && target.canStackWith( source );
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
        const bool bInvalidSplitRequest = VectorUtil::isValidIndex( _listSlot, slot ) == false || count <= 0 || _listSlot[static_cast<size_t>( slot )]._count <= count;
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
        if ( _bSlotLimit == SW_TRUE )
            return nullopt;
        InventorySlot piece = _listSlot[static_cast<size_t>( slot )];
        piece._count        = count;
        _listSlot[static_cast<size_t>( slot )]._count -= count;
        _listSlot.push_back( std::move( piece ) );
        ++_revision;
        return static_cast<int32>( _listSlot.size() ) - 1;
    }

    void Inventory::sortSlots()
    {
        // 먼저 겹칠 수 있는 것을 합친다.
        vector<InventorySlot> listStack;
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() )
                continue;
            const int32 maxStack = _pCatalog->getMaxStack( slot._itemID );
            int32       left     = slot._count;
            for ( InventorySlot& merged : listStack )
            {
                const bool bHasRoom        = left > 0 && maxStack > 1 && merged._count < maxStack;
                const bool bMergeIntoStack = bHasRoom && merged.canStackWith( slot );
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
        const ItemCatalog& catalog = *_pCatalog;
        VectorUtil::sort<SortStability::Stable>( listStack, [&catalog]( const InventorySlot& lhs, const InventorySlot& rhs )
        {
            const ItemDef*    pLhs        = catalog.find( lhs._itemID );
            const ItemDef*    pRhs        = catalog.find( rhs._itemID );
            const string_view lhsCategory = pLhs != nullptr ? string_view( pLhs->_category.c_str() ) : string_view();
            const string_view rhsCategory = pRhs != nullptr ? string_view( pRhs->_category.c_str() ) : string_view();
            if ( lhsCategory != rhsCategory )
                return lhsCategory < rhsCategory;
            const int32 lhsRarity = pLhs != nullptr ? pLhs->_rarity : 0;
            const int32 rhsRarity = pRhs != nullptr ? pRhs->_rarity : 0;
            if ( lhsRarity != rhsRarity )
                return lhsRarity > rhsRarity;
            return lhs._itemID.lexicalLess( rhs._itemID );
        } );
        for ( size_t index = 0; index < _listSlot.size(); ++index )
        {
            _listSlot[index] = index < listStack.size() ? listStack[index] : InventorySlot{};
        }
        ++_revision;
    }

    bool Inventory::reduceSlotDurability( int32 slot, float32 amount )
    {
        const bool bDamaging = _bDurability == SW_TRUE && amount > 0.0f;
        if ( bDamaging == false || VectorUtil::isValidIndex( _listSlot, slot ) == false )
            return false;
        InventorySlot& stack   = _listSlot[static_cast<size_t>( slot )];
        const bool     bUsable = stack.isEmpty() == false && stack._durability > 0.0f;
        if ( bUsable == false )
            return false;
        const DepletionResult<float32> taken = DepletionUtil::take( stack._durability, amount );
        ++_revision;
        if ( stack.isServerItem() )
        {
            // 원장이 원본이다. 칸의 값은 보고가 돌아올 때까지의 표시이고, 칸을 비우면 다음 지갑 반영이 되살린다
            InventoryServerWear* const pWear = VectorUtil::findBy<&InventoryServerWear::_instanceID>( _listServerWear, stack._instanceID );
            if ( pWear != nullptr )
                pWear->_wear += taken._taken;
            else
                _listServerWear.push_back( InventoryServerWear{ stack._instanceID, taken._taken } );
            return false;
        }
        if ( taken._bDepleted == SW_FALSE )
            return false;
        stack = InventorySlot{};
        return true;
    }

    vector<InventoryServerWear> Inventory::takeServerWear()
    {
        vector<InventoryServerWear> listWear;
        listWear.swap( _listServerWear );
        return listWear;
    }

    bool Inventory::restoreSlotDurability( int32 slot, float32 amount )
    {
        const bool bRepairing = _bDurability == SW_TRUE && amount > 0.0f;
        if ( bRepairing == false || VectorUtil::isValidIndex( _listSlot, slot ) == false )
            return false;
        InventorySlot& stack  = _listSlot[static_cast<size_t>( slot )];
        const bool     bLocal = stack.isEmpty() == false && stack.isServerItem() == false;
        const ItemDef* pDef   = bLocal ? getCatalog().find( stack._itemID ) : nullptr;
        if ( pDef == nullptr || stack._durability >= pDef->_maxDurability )
            return false;
        stack._durability = MathUtil::min( pDef->_maxDurability, stack._durability + amount );
        ++_revision;
        return true;
    }

    bool Inventory::consumeForAction( const hashed_string& itemID, const Delegate<bool()>& action )
    {
        const optional<int32> sourceSlot = findLastSlot( itemID );
        if ( sourceSlot.has_value() == false )
            return false;
        const InventorySlot taken = takeFromSlot( *sourceSlot, 1 );
        if ( action() )
            return true;
        // 뺀 칸에 되돌린다. 그 칸에 남은 것이 같은 묶음이면 하나를 더하고, 비었으면 조각을 둔다. 동작이 그사이 그 칸을 다른 것으로 채웠을 때만 넣기 규칙으로 돌린다.
        InventorySlot* const pSource = VectorUtil::isValidIndex( _listSlot, *sourceSlot ) ? &_listSlot[static_cast<size_t>( *sourceSlot )] : nullptr;
        InventorySlot        rest    = taken;
        rest._count                  = pSource != nullptr ? pSource->_count : 0;
        if ( pSource != nullptr && pSource->isEmpty() )
            *pSource = taken;
        else if ( pSource != nullptr && pSource->isSameContent( rest ) )
            ++pSource->_count;
        else if ( addStack( taken ) == false )
            SW_LOG_ERROR_ID( "Inventory.RefundFailed", "Item '%#' could not be returned after the action failed", itemID.c_str() );
        ++_revision;
        return false;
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

    const InventorySlot* Inventory::findFilledSlot( int32 slot ) const
    {
        const InventorySlot* const pSlot = VectorUtil::findAt( _listSlot, slot );
        return pSlot != nullptr && pSlot->isEmpty() == false ? pSlot : nullptr;
    }

    const InventorySlot* Inventory::findSlotWithCount( int32 slot, int32 count ) const
    {
        const InventorySlot* const pSlot = findFilledSlot( slot );
        return count > 0 && pSlot != nullptr && pSlot->_count >= count ? pSlot : nullptr;
    }

    int32 Inventory::getItemCount( const hashed_string& itemID ) const
    {
        int32 count = 0;
        for ( const InventorySlot& slot : _listSlot )
        {
            const bool bUsable = slot.isEmpty() == false && slot.isLocalItem( itemID );
            count += bUsable ? slot._count : 0;
        }
        return count;
    }

    bool Inventory::hasItems( const ItemStackList& items ) const
    {
        for ( const ItemStack& item : items.getItems() )
        {
            if ( getItemCount( item._itemID ) < item._count )
                return false;
        }
        return true;
    }

    bool Inventory::tryAddItem( const hashed_string& itemID, int32 count, int32 quality )
    {
        return hasRoomFor( itemID, count, quality ) && addItem( itemID, count, quality ) == count;
    }

    bool Inventory::hasRoomFor( const hashed_string& itemID, int32 count, int32 quality ) const
    {
        if ( computeWeightRoom( itemID, count ) < count )
            return false;
        if ( _bSlotLimit == SW_FALSE )
            return true;
        const int32 maxStack = _pCatalog->getMaxStack( itemID );
        int32       room     = 0;
        for ( const InventorySlot& slot : _listSlot )
        {
            if ( slot.isEmpty() )
                room += maxStack;
            else if ( slot.isStackOf( itemID, quality ) ) // `addItem` 이 쌓는 칸만 센다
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

    optional<int32> Inventory::findLastSlot( const hashed_string& itemID ) const
    {
        for ( size_t index = _listSlot.size(); index > 0; --index )
        {
            if ( _listSlot[index - 1].isEmpty() == false && _listSlot[index - 1].isLocalItem( itemID ) )
                return static_cast<int32>( index - 1 );
        }
        return nullopt;
    }

    int32 Inventory::countEmptySlots() const
    {
        return ContainerUtil::countIf( _listSlot, []( const InventorySlot& slot )
        { return slot.isEmpty(); } );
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

    void Inventory::serializeState( StateIO& io )
    {
        io.value( _maxWeight );
        io.validate( 0.0f <= _maxWeight );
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
        const size_t slotCount = _bSlotLimit == SW_TRUE ? _listSlot.size() : MathUtil::max( _listSlot.size(), listSaved.size() );
        fitSlots( listSaved, slotCount );
        ++_revision;
    }

    bool Inventory::setSlotCustomization( int32 slot, const CustomizationValueSet& values )
    {
        if ( findFilledSlot( slot ) == nullptr || _listSlot[static_cast<size_t>( slot )].setCustomization( values ) == false )
            return false;
        ++_revision;
        return true;
    }

    bool Inventory::setSlotInstance( int32 slot, const InventorySlot& item )
    {
        if ( findFilledSlot( slot ) == nullptr )
            return false;
        _listSlot[static_cast<size_t>( slot )].copyInstanceState( item );
        ++_revision;
        return true;
    }

    bool Inventory::restoreSlot( int32 slot, const InventorySlot& item )
    {
        if ( VectorUtil::isValidIndex( _listSlot, slot ) == false || _listSlot[static_cast<size_t>( slot )].isEmpty() == false )
            return false;
        _listSlot[static_cast<size_t>( slot )] = item;
        ++_revision;
        return true;
    }

    void Inventory::serializeSlot( StateIO& io, InventorySlot& slot )
    {
        if ( io.isReading() )
            slot = InventorySlot{};
        io.value( slot._itemID );
        io.value( slot._count );
        io.value( slot._quality );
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
        io.value( slot._enhanceLevel );
        io.value( slot._enhanceFailCount );
        io.value( slot._instanceID );
        io.list( slot._listSocketed, InventoryInternal::kSocketedStateMinBytes, [&io]( SocketedItem& socketed )
        {
            io.value( socketed._itemID );
            io.value( socketed._quality );
            (void)io.validate( 0 <= socketed._quality && ( socketed._quality == 0 || socketed.isEmpty() == false ) ); // 빈 칸에는 품질이 없다
        } );
        io.list( slot._evolution._listPastForm );
        io.list( slot._listOption, InventoryInternal::kOptionStateMinBytes, [&io]( RolledOption& option )
        {
            io.value( option._id );
            io.value( option._value );
        } );
        if ( io.isReading() )
        {
            if ( values.isEmpty() == false )
                values.setSchemaVersion( schemaVersion );
            (void)io.validate( slot.setCustomization( values ) );
        }
        (void)io.validate( 0 <= slot._enhanceLevel && 0 <= slot._enhanceFailCount && slot._listSocketed.size() <= InventorySlot::kMaxSockets );
        (void)io.validate( 0 <= slot._count && ( slot._count == 0 || slot._itemID.empty() == false ) );
        (void)io.validate( 0 <= slot._quality );
    }

} // namespace sw
