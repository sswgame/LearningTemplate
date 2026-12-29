#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include <limits>

namespace sw
{
    ItemStackList::ItemStackList()
        : _listStack{}
    {
    }

    bool ItemStackList::readLines( const XMLNode& node, const utf8* pChildName, ValidationContext& context )
    {
        bool bValid = true;
        for ( const XMLNode child : node.children( pChildName ) )
        {
            auto [line, bLineRead] = XMLFields::readProperties<ItemStackParams>( child, context ); // item 필수 · count >= 1(적지 않으면 한 개)은 PROPERTY 가 본다
            if ( bLineRead )
                addItem( line._item.key(), line._count );
            else
                bValid = false;
        }
        return bValid;
    }

    void ItemStackList::serializeState( StateIO& io )
    {
        vector<hashed_string> listItem;
        getItemIDs( listItem );
        VectorUtil::sort( listItem, HashedStringLexicalLess{} );
        uint32 itemCount = static_cast<uint32>( listItem.size() );
        io.serializeCount( sizeof( uint32 ) + sizeof( int32 ), itemCount );
        if ( io.isOk() == false )
            return;
        ItemStackList restored;
        for ( uint32 index = 0; index < itemCount; ++index )
        {
            hashed_string itemID = io.isWriting() ? listItem[index] : hashed_string{};
            int32         amount = io.isWriting() ? getItemCount( itemID ) : 0;
            io.value( itemID );
            io.value( amount );
            if ( io.isWriting() )
                continue;
            // 쓰는 쪽은 아이템마다 한 줄을 쓴다. 겹친 줄을 합치면 int32 를 넘겨 음수 개수가 된다.
            const bool bNewLine = itemID.empty() == false && amount > 0 && restored.getItemCount( itemID ) <= 0;
            if ( io.validate( bNewLine ) == false )
                return;
            restored.addItem( itemID, amount );
        }
        if ( io.isReading() )
            _listStack = std::move( restored._listStack );
    }

    bool ItemStackList::addItem( const hashed_string& itemID, int32 count )
    {
        if ( itemID.empty() || count <= 0 )
            return false;
        ItemStack* pStack = findStack( itemID );
        if ( pStack != nullptr )
        {
            if ( pStack->_count > std::numeric_limits<int32>::max() - count )
            {
                // 더하면 int32 를 넘어 음수 개수가 된다 — 지갑(`Wallet::add`)처럼 더하지 않고 알린다.
                SW_LOG_ERROR_ID( "ItemStackList.CountOverflow", "adding %# of '%#' to %# overflows the count - not added", count, itemID.c_str(), pStack->_count );
                return false;
            }
            pStack->_count += count;
            return true;
        }
        _listStack.push_back( ItemStack{ itemID, count } );
        return true;
    }

    bool ItemStackList::removeItem( const hashed_string& itemID, int32 count )
    {
        ItemStack* pStack        = findStack( itemID );
        const bool bCannotRemove = count <= 0 || pStack == nullptr || pStack->_count < count;
        if ( bCannotRemove )
            return false;
        pStack->_count -= count;
        if ( pStack->_count == 0 )
            VectorUtil::removeAt( _listStack, static_cast<size_t>( pStack - _listStack.data() ) );
        return true;
    }

    bool ItemStackList::tryRemoveAll( const ItemStackList& cost )
    {
        SW_ASSERT( &cost != this );
        for ( const ItemStack& stack : cost._listStack )
        {
            if ( hasItem( stack._itemID, stack._count ) == false )
                return false;
        }
        // 목록은 아이템마다 한 줄이라 위에서 본 수가 그대로 빠진다.
        for ( const ItemStack& stack : cost._listStack )
        {
            const bool bRemoved = removeItem( stack._itemID, stack._count );
            SW_ASSERT( bRemoved );
            (void)bRemoved;
        }
        return true;
    }

    bool ItemStackList::moveItemTo( ItemStackList& target, const hashed_string& itemID, int32 count )
    {
        if ( &target == this || removeItem( itemID, count ) == false )
            return false;
        if ( target.addItem( itemID, count ) )
            return true;
        addItem( itemID, count ); // 받는 쪽 개수가 넘쳐 거절됐다. 방금 뺀 만큼 돌려 놓으니 이쪽은 넘치지 않는다.
        return false;
    }

    int32 ItemStackList::getItemCount( const hashed_string& itemID ) const
    {
        const ItemStack* pStack = VectorUtil::findBy<&ItemStack::_itemID>( _listStack, itemID );
        return pStack != nullptr ? pStack->_count : 0;
    }

    int32 ItemStackList::getTotalCount() const
    {
        int64 total = 0; // 칸마다는 int32 안이어도 합은 넘칠 수 있다
        for ( const ItemStack& stack : _listStack )
        {
            total += stack._count;
        }
        return static_cast<int32>( MathUtil::min<int64>( total, std::numeric_limits<int32>::max() ) );
    }

    bool ItemStackList::hasSameItems( const ItemStackList& other ) const
    {
        if ( _listStack.size() != other._listStack.size() )
            return false;
        // 같은 아이템은 한 원소로 합쳐 있으니 수가 같고 이쪽 원소가 모두 맞으면 같다.
        for ( const ItemStack& stack : _listStack )
        {
            if ( other.getItemCount( stack._itemID ) != stack._count )
                return false;
        }
        return true;
    }

    void ItemStackList::getItemIDs( vector<hashed_string>& outListItem ) const
    {
        outListItem.clear();
        outListItem.reserve( _listStack.size() );
        for ( const ItemStack& stack : _listStack )
        {
            outListItem.push_back( stack._itemID );
        }
    }

    ItemStack* ItemStackList::findStack( const hashed_string& itemID )
    {
        return VectorUtil::findBy<&ItemStack::_itemID>( _listStack, itemID );
    }
} // namespace sw
