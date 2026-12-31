#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"

#include "Core/Container/array.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

namespace sw
{
    namespace
    {
        constexpr size_t kBlockTableSize = 256; ///< `VoxelBlockIndex` 가 담는 번호 수

        /** @brief 청크에서 공기가 아닌 가장 높은 y 에 1 을 더한 높이입니다. 모두 공기이면 0 입니다. */
        int32 computeFilledHeight( const VoxelWorld::Chunk& chunk )
        {
            constexpr int32 kLayerSize = kVoxelChunkSize * kVoxelChunkSize;
            for ( int32 index = static_cast<int32>( chunk._listBlock.size() ) - 1; index >= 0; --index )
            {
                if ( chunk._listBlock[static_cast<size_t>( index )] != kVoxelAirBlock )
                    return index / kLayerSize + 1;
            }
            return 0;
        }
    } // namespace

    VoxelLight::VoxelLight()
        : _listLevel{}
        , _originX{ 0 }
        , _originZ{ 0 }
        , _sizeX{ 0 }
        , _sizeZ{ 0 }
    {
    }

    void VoxelLight::compute( const VoxelWorld& world, int32 minX, int32 minZ, int32 sizeX, int32 sizeZ, uint8 skyLevel )
    {
        _originX = minX - kReach;
        _originZ = minZ - kReach;
        _sizeX   = sizeX + kReach * 2;
        _sizeZ   = sizeZ + kReach * 2;

        array<bool, kBlockTableSize>  arrOpaque{};
        array<uint8, kBlockTableSize> arrEmission{};
        if ( const VoxelBlockCatalog* pCatalog = world.getCatalog() )
        {
            for ( const VoxelBlockDef& block : pCatalog->getBlocks() )
            {
                arrOpaque[block._index]   = block._bOpaque;
                arrEmission[block._index] = static_cast<uint8>( block._light );
            }
        }

        // 청크 안은 이어진 배열이라 청크를 한 번씩만 찾는다. 없는 청크는 공기다.
        const int32                      firstChunkX = VoxelWorld::toChunkCoord( _originX );
        const int32                      firstChunkZ = VoxelWorld::toChunkCoord( _originZ );
        const int32                      chunkCountX = VoxelWorld::toChunkCoord( _originX + _sizeX - 1 ) - firstChunkX + 1;
        const int32                      chunkCountZ = VoxelWorld::toChunkCoord( _originZ + _sizeZ - 1 ) - firstChunkZ + 1;
        vector<const VoxelWorld::Chunk*> listChunk;
        listChunk.reserve( static_cast<size_t>( chunkCountX ) * static_cast<size_t>( chunkCountZ ) );
        int32 filledHeight = 0; // 상자에서 공기가 아닌 블록이 닿는 높이 — 그 위는 모두 트인 하늘이라 칸마다 읽지 않는다
        for ( int32 chunkIndex = 0; chunkIndex < chunkCountX * chunkCountZ; ++chunkIndex )
        {
            const VoxelWorld::Chunk* const pChunk = world.findChunk( firstChunkX + chunkIndex % chunkCountX, firstChunkZ + chunkIndex / chunkCountX );
            listChunk.push_back( pChunk );
            if ( pChunk != nullptr )
                filledHeight = MathUtil::max( filledHeight, computeFilledHeight( *pChunk ) );
        }

        const size_t cellCount = static_cast<size_t>( _sizeX ) * static_cast<size_t>( _sizeZ ) * static_cast<size_t>( kVoxelChunkHeight );
        _listLevel.assign( cellCount, skyLevel );
        vector<uint8> listOpaque( cellCount, uint8{} );
        vector<int32> listFloor( static_cast<size_t>( _sizeX ) * static_cast<size_t>( _sizeZ ), filledHeight ); // 기둥마다 하늘이 트인 가장 낮은 y
        vector<int32> arrQueue[kMaxLevel + 1];
        for ( int32 y = filledHeight - 1; y >= 0; --y )
        {
            for ( int32 localZ = 0; localZ < _sizeZ; ++localZ )
            {
                const int32 z      = _originZ + localZ;
                const int32 chunkZ = VoxelWorld::toChunkCoord( z );
                for ( int32 chunkColumn = 0; chunkColumn < chunkCountX; ++chunkColumn )
                {
                    const VoxelWorld::Chunk* const pChunk    = listChunk[static_cast<size_t>( ( chunkZ - firstChunkZ ) * chunkCountX + chunkColumn )];
                    const int32                    chunkMinX = ( firstChunkX + chunkColumn ) * kVoxelChunkSize - _originX; // 상자 지역 좌표
                    const VoxelBlockIndex* const   pRow      = pChunk != nullptr ? pChunk->_listBlock.data() + VoxelWorld::Chunk::computeLocalIndex( 0, y, z - chunkZ * kVoxelChunkSize ) : nullptr;
                    const int32                    endX      = MathUtil::min( chunkMinX + kVoxelChunkSize, _sizeX );
                    for ( int32 localX = MathUtil::max( chunkMinX, 0 ); localX < endX; ++localX )
                    {
                        const VoxelBlockIndex block     = pRow != nullptr ? pRow[localX - chunkMinX] : kVoxelAirBlock;
                        const int32           index     = computeIndex( localX, y, localZ );
                        int32&                openFloor = listFloor[static_cast<size_t>( localZ * _sizeX + localX )];
                        const bool            bOpenSky  = openFloor == y + 1 && arrOpaque[block] == false;
                        const uint8           sky       = bOpenSky ? skyLevel : uint8{};
                        const uint8           emission  = arrEmission[block];
                        if ( bOpenSky )
                            openFloor = y;
                        listOpaque[static_cast<size_t>( index )] = arrOpaque[block];
                        _listLevel[static_cast<size_t>( index )] = MathUtil::max( sky, emission );
                        if ( emission > sky )
                            arrQueue[emission].push_back( index );
                    }
                }
            }
        }
        // 하늘빛은 트이지 않은 칸이 옆에 있는 칸에서만 번진다. 이웃 기둥이 더 높은 데서 막혔으면 그 사이의 칸이다(바로 아래는 불투명이라 번지지 않는다).
        for ( int32 localZ = 0; localZ < _sizeZ; ++localZ )
        {
            for ( int32 localX = 0; localX < _sizeX; ++localX )
            {
                const int32 column        = localZ * _sizeX + localX;
                const int32 openFloor     = listFloor[static_cast<size_t>( column )];
                int32       neighborFloor = openFloor;
                if ( 0 < localX )
                    neighborFloor = MathUtil::max( neighborFloor, listFloor[static_cast<size_t>( column - 1 )] );
                if ( localX + 1 < _sizeX )
                    neighborFloor = MathUtil::max( neighborFloor, listFloor[static_cast<size_t>( column + 1 )] );
                if ( 0 < localZ )
                    neighborFloor = MathUtil::max( neighborFloor, listFloor[static_cast<size_t>( column - _sizeX )] );
                if ( localZ + 1 < _sizeZ )
                    neighborFloor = MathUtil::max( neighborFloor, listFloor[static_cast<size_t>( column + _sizeX )] );
                for ( int32 y = openFloor; y < neighborFloor; ++y )
                {
                    arrQueue[skyLevel].push_back( computeIndex( localX, y, localZ ) );
                }
            }
        }

        // 밝은 단계부터 번지면 칸마다 한 번만 확정된다.
        const int32 strideZ = _sizeX;
        const int32 strideY = _sizeX * _sizeZ;
        for ( int32 level = kMaxLevel; level > 1; --level )
        {
            const uint8 nextLevel = static_cast<uint8>( level - 1 );
            for ( const int32 index : arrQueue[level] )
            {
                if ( _listLevel[static_cast<size_t>( index )] != level )
                    continue;
                const int32 localX        = index % _sizeX;
                const int32 localZ        = ( index / strideZ ) % _sizeZ;
                const int32 y             = index / strideY;
                const auto  spreadToIndex = [this, &listOpaque, &arrQueue, nextLevel]( int32 neighbor )
                {
                    const size_t target = static_cast<size_t>( neighbor );
                    if ( listOpaque[target] || _listLevel[target] >= nextLevel )
                        return;
                    _listLevel[target] = nextLevel;
                    arrQueue[nextLevel].push_back( neighbor );
                };
                if ( 0 < localX )
                    spreadToIndex( index - 1 );
                if ( localX + 1 < _sizeX )
                    spreadToIndex( index + 1 );
                if ( 0 < localZ )
                    spreadToIndex( index - strideZ );
                if ( localZ + 1 < _sizeZ )
                    spreadToIndex( index + strideZ );
                if ( 0 < y )
                    spreadToIndex( index - strideY );
                if ( y + 1 < kVoxelChunkHeight )
                    spreadToIndex( index + strideY );
            }
        }
    }

    uint8 VoxelLight::getLevel( int32 x, int32 y, int32 z ) const
    {
        const int32 localX    = x - _originX;
        const int32 localZ    = z - _originZ;
        const bool  bInHeight = 0 <= y && y < kVoxelChunkHeight;
        const bool  bInX      = 0 <= localX && localX < _sizeX;
        const bool  bInZ      = 0 <= localZ && localZ < _sizeZ;
        const bool  bInColumn = bInX && bInZ;
        if ( bInHeight == false || bInColumn == false )
            return kMaxLevel;
        return _listLevel[static_cast<size_t>( computeIndex( localX, y, localZ ) )];
    }
} // namespace sw
