#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"

#include "Core/Container/array.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

namespace sw
{
    namespace
    {
        struct VoxelLightInternal
        {
            static constexpr size_t kBlockTableSize = 256; ///< `VoxelBlockIndex` 가 담는 번호 수
        };
    } // namespace
} // namespace sw

namespace sw
{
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

        array<bool, VoxelLightInternal::kBlockTableSize>  arrOpaque{};
        array<uint8, VoxelLightInternal::kBlockTableSize> arrEmission{};
        if ( const VoxelBlockCatalog* pCatalog = world.getCatalog() )
        {
            for ( const VoxelBlockDef& block : pCatalog->getBlocks() )
            {
                arrOpaque[block._index]   = block._bOpaque;
                arrEmission[block._index] = static_cast<uint8>( block._light );
            }
        }

        const size_t cellCount = static_cast<size_t>( _sizeX ) * static_cast<size_t>( _sizeZ ) * static_cast<size_t>( kVoxelChunkHeight );
        _listLevel.assign( cellCount, uint8{} );
        vector<uint8> listOpaque( cellCount, uint8{} );
        vector<int32> arrQueue[kMaxLevel + 1];
        for ( int32 localZ = 0; localZ < _sizeZ; ++localZ )
        {
            for ( int32 localX = 0; localX < _sizeX; ++localX )
            {
                const int32 x        = _originX + localX;
                const int32 z        = _originZ + localZ;
                bool        bOpenSky = true;
                // 기둥 하나는 청크 하나다 — 칸마다 월드 사전을 찾지 않는다. 없는 청크는 공기다.
                const int32             chunkX = VoxelWorld::toChunkCoord( x );
                const int32             chunkZ = VoxelWorld::toChunkCoord( z );
                const VoxelChunk* const pChunk = world.findChunk( chunkX, chunkZ );
                for ( int32 y = kVoxelChunkHeight - 1; y >= 0; --y )
                {
                    const VoxelBlockIndex block              = pChunk != nullptr ? pChunk->_listBlock[VoxelChunk::computeLocalIndex( x - chunkX * kVoxelChunkSize, y, z - chunkZ * kVoxelChunkSize )] : kVoxelAirBlock;
                    const int32           index              = computeIndex( localX, y, localZ );
                    listOpaque[static_cast<size_t>( index )] = arrOpaque[block];
                    bOpenSky                                 = bOpenSky && arrOpaque[block] == false;
                    const uint8 level                        = MathUtil::max( bOpenSky ? skyLevel : uint8{}, arrEmission[block] );
                    if ( level == uint8{} )
                        continue;
                    _listLevel[static_cast<size_t>( index )] = level;
                    arrQueue[level].push_back( index );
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
