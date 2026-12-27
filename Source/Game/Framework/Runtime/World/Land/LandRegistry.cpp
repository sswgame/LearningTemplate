#include "pch.h"

#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Math/MathUtil.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/GridTopologyIO.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

namespace sw
{
    LandRegistry::LandRegistry()
        : _listCell{}
        , _listOwnerName{}
        , _topology{}
        , _origin{}
        , _cellSize{ 1.0f }
        , _revision{ 0 }
    {
    }

    void LandRegistry::initialize( int32 width, int32 height, float32 cellSize, const AbsolutePosition& origin )
    {
        SW_ASSERT( cellSize > 0.0f ); // 전제 조건이다. 맞춰 돌지 않는다(판 상태는 받을 때 거절한다)
        _topology = GridTopology( width, height );
        _listCell.assign( static_cast<size_t>( _topology.getCellCount() ), Cell{} );
        _listOwnerName.clear();
        _origin   = origin._value;
        _cellSize = cellSize;
        ++_revision;
    }

    uint16 LandRegistry::registerOwner( const hashed_string& ownerName )
    {
        if ( ownerName.empty() || isInitialized() == false )
            return kNoOwner;
        const optional<size_t> existingIndex = VectorUtil::findIndex( _listOwnerName, ownerName );
        if ( existingIndex.has_value() )
            return static_cast<uint16>( *existingIndex + 1 );
        if ( _listOwnerName.size() >= kMaxOwnerCount )
            return kNoOwner;
        _listOwnerName.push_back( ownerName );
        return static_cast<uint16>( _listOwnerName.size() );
    }

    bool LandRegistry::claimRect( uint16 owner, int32 minX, int32 minY, int32 maxX, int32 maxY, LandTraversal claim )
    {
        const bool bValid = owner != kNoOwner && owner <= _listOwnerName.size() && minX <= maxX && minY <= maxY && _topology.isInside( minX, minY ) &&
                            _topology.isInside( maxX, maxY );
        if ( bValid == false )
            return false;
        for ( int32 y = minY; y <= maxY; ++y )
        {
            for ( int32 x = minX; x <= maxX; ++x )
            {
                if ( isUsableBy( owner, x, y ) == false )
                    return false;
            }
        }
        for ( int32 y = minY; y <= maxY; ++y )
        {
            for ( int32 x = minX; x <= maxX; ++x )
            {
                Cell& cell      = _listCell[static_cast<size_t>( _topology.toIndex( x, y ) )];
                cell._owner     = owner;
                cell._bBlocking = claim == LandTraversal::Blocking ? SW_TRUE : SW_FALSE;
            }
        }
        ++_revision;
        return true;
    }

    void LandRegistry::releaseRect( uint16 owner, int32 minX, int32 minY, int32 maxX, int32 maxY )
    {
        if ( owner == kNoOwner )
            return;
        const int32 fromX    = MathUtil::max( 0, minX );
        const int32 fromY    = MathUtil::max( 0, minY );
        const int32 toX      = MathUtil::min( _topology._width - 1, maxX );
        const int32 toY      = MathUtil::min( _topology._height - 1, maxY );
        bool        bChanged = false;
        for ( int32 y = fromY; y <= toY; ++y )
        {
            for ( int32 x = fromX; x <= toX; ++x )
            {
                Cell& cell = _listCell[static_cast<size_t>( _topology.toIndex( x, y ) )];
                if ( cell._owner != owner )
                    continue;
                cell     = Cell{};
                bChanged = true;
            }
        }
        if ( bChanged )
            ++_revision;
    }

    bool LandRegistry::claimWorldRect( uint16 owner, const AbsolutePosition& center, const float3& size, LandTraversal claim )
    {
        int2 minCell;
        int2 maxCell;
        computeWorldRect( center, size, minCell, maxCell );
        return claimRect( owner, minCell._x, minCell._y, maxCell._x, maxCell._y, claim );
    }

    void LandRegistry::releaseWorldRect( uint16 owner, const AbsolutePosition& center, const float3& size )
    {
        int2 minCell;
        int2 maxCell;
        computeWorldRect( center, size, minCell, maxCell );
        releaseRect( owner, minCell._x, minCell._y, maxCell._x, maxCell._y );
    }

    uint16 LandRegistry::getOwner( int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( x, y );
        return cellIndex.has_value() ? _listCell[*cellIndex]._owner : kNoOwner;
    }

    hashed_string LandRegistry::getOwnerName( int32 x, int32 y ) const
    {
        const uint16 owner = getOwner( x, y );
        return owner != kNoOwner ? _listOwnerName[static_cast<size_t>( owner - 1 )] : hashed_string{};
    }

    bool LandRegistry::isUsableBy( uint16 owner, int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( x, y );
        if ( cellIndex.has_value() == false )
            return false;
        const uint16 cellOwner = _listCell[*cellIndex]._owner;
        return cellOwner == kNoOwner || cellOwner == owner;
    }

    bool LandRegistry::isBlockedFor( uint16 owner, int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = _topology.findOffset( x, y );
        if ( cellIndex.has_value() == false )
            return false;
        const Cell& cell = _listCell[*cellIndex];
        return cell._owner != kNoOwner && cell._owner != owner && cell._bBlocking == SW_TRUE;
    }

    int2 LandRegistry::computeCell( const AbsolutePosition& position ) const
    {
        return int2{ GridTopology::floorToCoordinate( ( position._value._x - _origin._x ) / _cellSize ),
                     GridTopology::floorToCoordinate( ( position._value._z - _origin._z ) / _cellSize ) };
    }

    void LandRegistry::computeWorldRect( const AbsolutePosition& center, const float3& size, int2& outMin, int2& outMax ) const
    {
        const float32 halfX = MathUtil::max( 0.0f, size._x * 0.5f - MathUtil::kLooseEpsilon );
        const float32 halfZ = MathUtil::max( 0.0f, size._z * 0.5f - MathUtil::kLooseEpsilon );
        outMin              = computeCell( center + float3{ -halfX, 0.0f, -halfZ } );
        outMax              = computeCell( center + float3{ halfX, 0.0f, halfZ } );
    }

    void LandRegistry::serializeState( StateIO& io )
    {
        // 땅 크기는 설정이 정한다 — 저장된 크기로 읽어 같은 좌표에 옮긴다(감사 A-6, `GridTopologyIO::serializeCells`).
        const GridTopology savedTopology = GridTopologyIO::serializeSize( io, _topology );
        uint32             ownerCount    = static_cast<uint32>( _listOwnerName.size() );
        io.count( sizeof( uint32 ), ownerCount );
        if ( io.isOk() == false )
            return;
        // 읽기가 지면 그 사이 등록한 주인 이름을 되돌린다 — 칸은 그대로인데 이름만 남으면 쓰이지 않는 이름이 상한(`kMaxOwnerCount`)을 먹는다
        const size_t    ownerCountBefore = _listOwnerName.size();
        const ScopeExit dropOwnersOnFailure{ [this, &io, ownerCountBefore]()
        {
            if ( io.isReading() && io.isOk() == false )
                _listOwnerName.resize( ownerCountBefore );
        } };
        // 저장된 번호(1..) → 지금 번호. 이름이 지금 등록에 없으면 새로 등록한다(그 키트가 아직 묶이지 않았어도 칸은 그 이름의 것이다).
        vector<uint16> listOwnerMap;
        for ( uint32 index = 0; index < ownerCount; ++index )
        {
            hashed_string ownerName = io.isWriting() ? _listOwnerName[index] : hashed_string{};
            io.value( ownerName );
            if ( io.isReading() )
            {
                if ( io.isOk() == false || io.validate( ownerName.empty() == false ) == false )
                    return;
                const uint16 owner = registerOwner( ownerName );
                if ( io.validate( owner != kNoOwner ) == false )
                    return;
                listOwnerMap.push_back( owner );
            }
        }
        // 칸마다 주인(2) + 막음(1)
        GridTopologyIO::serializeCells(
            io, _topology, savedTopology, _listCell, kCellStateMinBytes,
            [&]( StateIO& cellIO, Cell& cell )
        {
            uint16 savedOwner = cell._owner;
            uint8  bBlocking  = cell._bBlocking;
            cellIO.value( savedOwner );
            cellIO.value( bBlocking );
            if ( cellIO.isWriting() )
                return;
            if ( cellIO.validate( savedOwner <= ownerCount && bBlocking <= SW_TRUE ) == false )
                return;
            cell._owner     = savedOwner == kNoOwner ? kNoOwner : listOwnerMap[static_cast<size_t>( savedOwner - 1 )];
            cell._bBlocking = savedOwner == kNoOwner ? SW_FALSE : bBlocking;
        },
            []( const Cell& cell )
        { return cell._owner == kNoOwner; } );
        if ( io.isReading() && io.isOk() )
            ++_revision;
    }

} // namespace sw
