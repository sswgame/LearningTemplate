#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/GridInventory.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    GridInventory::GridInventory()
        : _listCell{}
        , _shapeLookup{}
    {
    }

    bool GridInventory::initialize( const ShapeDelegate& shapeLookup, int32 width, int32 height )
    {
        const bool bSizeValid = 1 <= width && width <= kMaxSide && 1 <= height && height <= kMaxSide;
        if ( bSizeValid == false )
        {
            SW_LOG_ERROR_ID( "GridInventory.GridInventoryRefusedXCells", "GridInventory: refused %# x %# cells - both must be between 1 and %#", width, height, kMaxSide );
            return false;
        }
        _shapeLookup = shapeLookup;
        _topology    = GridTopology( width, height );
        _listItem.clear();
        _listCell.assign( static_cast<size_t>( _topology.getCellCount() ), kNoInstance );
        return true;
    }

    void GridInventory::clear()
    {
        _listItem.clear();
        _listCell.assign( _listCell.size(), kNoInstance );
    }

    bool GridInventory::resize( int32 width, int32 height )
    {
        const bool bSizeValid = 1 <= width && width <= kMaxSide && 1 <= height && height <= kMaxSide;
        if ( bSizeValid == false )
            return false;
        const GridTopology     previousTopology = _topology;
        const vector<GridItem> listPreviousItem = _listItem;
        const vector<uint32>   listPreviousCell = _listCell;
        _topology                               = GridTopology( width, height );
        _listCell.assign( static_cast<size_t>( _topology.getCellCount() ), kNoInstance );
        // 새 격자에 그대로 들어가는 것을 먼저 두고, 밖에 걸친 것만 빈 자리를 찾는다 — 안의 아이템은 자리가 바뀌지 않는다.
        vector<size_t> listOutside;
        for ( size_t index = 0; index < _listItem.size(); ++index )
        {
            const GridItem& item = _listItem[index];
            if ( canPlace( item._itemID, item._x, item._y, item._bRotated == SW_TRUE ) )
                fillItemCells( item, item._instanceID );
            else
                listOutside.push_back( index );
        }
        for ( const size_t index : listOutside )
        {
            GridItem& item     = _listItem[index];
            int32     x        = 0;
            int32     y        = 0;
            bool      bRotated = false;
            if ( tryGetFreeSpot( item._itemID, x, y, bRotated ) == false )
            {
                _topology = previousTopology;
                _listItem = listPreviousItem;
                _listCell = listPreviousCell;
                return false;
            }
            item._x        = x;
            item._y        = y;
            item._bRotated = bRotated ? SW_TRUE : SW_FALSE;
            fillItemCells( item, item._instanceID );
        }
        return true;
    }

    bool GridInventory::canPlace( const hashed_string& itemID, int32 x, int32 y, bool bRotated, uint32 ignoreInstanceID ) const
    {
        GridItemShape shape;
        if ( tryGetShape( itemID, shape ) == false )
            return false;
        int32 footWidth  = 0;
        int32 footHeight = 0;
        computeFootprint( shape, bRotated, footWidth, footHeight );
        return isAreaFree( x, y, footWidth, footHeight, ignoreInstanceID );
    }

    bool GridInventory::isAreaFree( int32 x, int32 y, int32 width, int32 height, uint32 ignoreInstanceID ) const
    {
        if ( _topology.isRectInside( int2{ x, y }, int2{ width, height } ) == false )
            return false;
        for ( int32 cellY = y; cellY < y + height; ++cellY )
        {
            for ( int32 cellX = x; cellX < x + width; ++cellX )
            {
                const uint32 occupant = _listCell[static_cast<size_t>( _topology.toIndex( cellX, cellY ) )];
                if ( occupant != kNoInstance && occupant != ignoreInstanceID )
                    return false;
            }
        }
        return true;
    }

    bool GridInventory::tryGetFreeSpot( const hashed_string& itemID, int32& outX, int32& outY, bool& outbRotated ) const
    {
        GridItemShape shape; // 모양은 칸마다 묻지 않고 한 번만 묻는다
        if ( tryGetShape( itemID, shape ) == false )
            return false;
        for ( int32 rotation = 0; rotation < 2; ++rotation )
        {
            const bool bRotated   = rotation == 1;
            int32      footWidth  = 0;
            int32      footHeight = 0;
            computeFootprint( shape, bRotated, footWidth, footHeight );
            for ( int32 y = 0; y < _topology._height; ++y )
            {
                for ( int32 x = 0; x < _topology._width; ++x )
                {
                    if ( isAreaFree( x, y, footWidth, footHeight, kNoInstance ) )
                    {
                        outX        = x;
                        outY        = y;
                        outbRotated = bRotated;
                        return true;
                    }
                }
            }
        }
        return false;
    }

    optional<uint32> GridInventory::placeItem( const hashed_string& itemID, int32 count, int32 x, int32 y, bool bRotated, int32 quality )
    {
        GridItemShape shape;
        const bool    bCannotAddItem = tryGetShape( itemID, shape ) == false || count <= 0 || count > shape._maxStack || canPlace( itemID, x, y, bRotated ) == false;
        const bool    bInvalidStack  = _nextInstanceID == kNoInstance || quality < 0; // 번호가 다 돌면 옛 번호와 겹치므로 놓지 않는다
        if ( bCannotAddItem || bInvalidStack )
            return nullopt;
        GridItem item;
        item._itemID     = itemID;
        item._instanceID = _nextInstanceID++;
        item._count      = count;
        item._quality    = quality;
        item._x          = x;
        item._y          = y;
        item._bRotated   = bRotated ? SW_TRUE : SW_FALSE;
        _listItem.push_back( item );
        fillItemCells( item, item._instanceID );
        return item._instanceID;
    }

    int32 GridInventory::addItem( const hashed_string& itemID, int32 count, int32 quality )
    {
        GridItemShape shape;
        const bool    bNothingToAdd = count <= 0 || quality < 0;
        if ( bNothingToAdd || tryGetShape( itemID, shape ) == false )
            return 0;
        int32 remaining = count;
        for ( GridItem& item : _listItem )
        {
            if ( remaining <= 0 )
                break;
            const bool bSameStack = item._itemID == itemID && item._quality == quality; // 가방(`InventorySlot::isStackOf`)과 같은 겹침 키
            if ( bSameStack == false || item._count >= shape._maxStack )
                continue;
            const int32 moved = MathUtil::min( remaining, shape._maxStack - item._count );
            item._count += moved;
            remaining -= moved;
        }
        while ( remaining > 0 )
        {
            int32 x        = 0;
            int32 y        = 0;
            bool  bRotated = false;
            if ( tryGetFreeSpot( itemID, x, y, bRotated ) == false )
                break;
            const int32 stackCount = MathUtil::min( remaining, shape._maxStack );
            if ( placeItem( itemID, stackCount, x, y, bRotated, quality ).has_value() == false )
                break;
            remaining -= stackCount;
        }
        return count - remaining;
    }

    bool GridInventory::removeItem( const hashed_string& itemID, int32 count )
    {
        if ( count <= 0 || getItemCount( itemID ) < count )
            return false;
        int32 remaining = count;
        for ( size_t itemIndex = _listItem.size(); itemIndex > 0 && remaining > 0; --itemIndex )
        {
            GridItem& item = _listItem[itemIndex - 1];
            if ( item._itemID != itemID )
                continue;
            const int32 taken = MathUtil::min( remaining, item._count );
            item._count -= taken;
            remaining -= taken;
            if ( item._count <= 0 )
                removeItemAt( itemIndex - 1 );
        }
        return true;
    }

    int32 GridInventory::takeFromInstance( uint32 instanceID, int32 count )
    {
        const optional<int32> foundIndex = findItemIndex( instanceID );
        if ( foundIndex.has_value() == false || count <= 0 )
            return 0;
        const int32 itemIndex = *foundIndex;
        GridItem&   item      = _listItem[static_cast<size_t>( itemIndex )];
        const int32 taken     = MathUtil::min( count, item._count );
        item._count -= taken;
        if ( item._count <= 0 )
            removeItemAt( static_cast<size_t>( itemIndex ) );
        return taken;
    }

    bool GridInventory::moveItem( uint32 instanceID, int32 x, int32 y, bool bRotated )
    {
        const optional<int32> itemIndex = findItemIndex( instanceID );
        if ( itemIndex.has_value() == false )
            return false;
        GridItem& item = _listItem[static_cast<size_t>( *itemIndex )];
        if ( canPlace( item._itemID, x, y, bRotated, instanceID ) == false )
            return false;
        fillItemCells( item, kNoInstance );
        item._x        = x;
        item._y        = y;
        item._bRotated = bRotated ? SW_TRUE : SW_FALSE;
        fillItemCells( item, instanceID );
        return true;
    }

    optional<uint32> GridInventory::findInstanceAt( int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( x, y );
        if ( cellIndex.has_value() == false )
            return nullopt;
        const uint32 occupant = _listCell[*cellIndex];
        return occupant != kNoInstance ? optional<uint32>( occupant ) : nullopt;
    }

    const GridItem* GridInventory::findInstance( uint32 instanceID ) const
    {
        const optional<int32> itemIndex = findItemIndex( instanceID );
        return itemIndex.has_value() ? &_listItem[static_cast<size_t>( *itemIndex )] : nullptr;
    }

    int32 GridInventory::getItemCount( const hashed_string& itemID ) const
    {
        int32 total = 0;
        for ( const GridItem& item : _listItem )
        {
            if ( item._itemID == itemID )
                total += item._count;
        }
        return total;
    }

    int32 GridInventory::countFreeCells() const
    {
        return ContainerUtil::countIf( _listCell, []( const uint32 occupant )
        { return occupant == kNoInstance; } );
    }

    bool GridInventory::tryGetShape( const hashed_string& itemID, GridItemShape& outShape ) const
    {
        if ( _shapeLookup.isBound() == false || _shapeLookup( itemID, outShape ) == false )
            return false;
        outShape._width    = MathUtil::max( 1, outShape._width );
        outShape._height   = MathUtil::max( 1, outShape._height );
        outShape._maxStack = MathUtil::max( 1, outShape._maxStack );
        return true;
    }

    optional<int32> GridInventory::findItemIndex( uint32 instanceID ) const
    {
        return VectorUtil::findIndexBy<&GridItem::_instanceID, int32>( _listItem, instanceID );
    }

    void GridInventory::computeFootprint( const GridItemShape& shape, bool bRotated, int32& outWidth, int32& outHeight ) const
    {
        outWidth  = bRotated ? shape._height : shape._width;
        outHeight = bRotated ? shape._width : shape._height;
    }

    void GridInventory::fillItemCells( const GridItem& item, uint32 value )
    {
        GridItemShape shape;
        if ( tryGetShape( item._itemID, shape ) == false )
            return;
        int32 footWidth  = 0;
        int32 footHeight = 0;
        computeFootprint( shape, item._bRotated == SW_TRUE, footWidth, footHeight );
        for ( int32 cellY = item._y; cellY < item._y + footHeight && cellY < _topology._height; ++cellY )
        {
            for ( int32 cellX = item._x; cellX < item._x + footWidth && cellX < _topology._width; ++cellX )
            {
                _listCell[static_cast<size_t>( _topology.toIndex( cellX, cellY ) )] = value;
            }
        }
    }

    void GridInventory::removeItemAt( size_t itemIndex )
    {
        fillItemCells( _listItem[itemIndex], kNoInstance );
        VectorUtil::removeAt( _listItem, static_cast<size_t>( itemIndex ) );
    }

    void GridInventory::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 번호 · 개수 · 회전의 범위는 칸의 `PROPERTY( Min · Max )` 가, 크기의 음수는 `GridTopology::serializeState` 가 막는다
        if ( io.isReading() == false || io.isOk() == false )
            return;
        // 칸 사이 검사 — 아이템 번호는 겹치지 않고 다음 번호보다 작으며, 아이템은 모두 격자 안에 겹치지 않게 놓인다(다시 놓아 본다)
        const bool bSizeValid = _topology._width <= kMaxSide && _topology._height <= kMaxSide;
        if ( io.validate( bSizeValid && VectorUtil::findDuplicateBy<&GridItem::_instanceID>( _listItem ) == nullptr ) == false )
            return;
        _listCell.assign( static_cast<size_t>( _topology.getCellCount() ), kNoInstance );
        for ( const GridItem& item : _listItem )
        {
            if ( io.validate( item._instanceID < _nextInstanceID && canPlace( item._itemID, item._x, item._y, item._bRotated == SW_TRUE ) ) == false )
                return;
            fillItemCells( item, item._instanceID );
        }
    }

} // namespace sw
