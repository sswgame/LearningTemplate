#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Rule/VoxelTerrainRules.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/ValueNoise.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Rule/VoxelWorld.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"

namespace sw
{
    namespace
    {
        /** @brief 생성할 청크 하나의 블록입니다. 청크 밖 좌표는 읽으면 공기이고 쓰기는 버린다 — 이웃 청크에 선 나무의 잎이 이 청크에 걸친 몫만 남는다. */
        struct VoxelTerrainChunk
        {
            vector<VoxelBlockIndex>& _listBlock;
            int32                    _originX;
            int32                    _originZ;

            bool contains( int32 x, int32 y, int32 z ) const
            {
                return x >= _originX && z >= _originZ && x < _originX + kVoxelChunkSize && z < _originZ + kVoxelChunkSize && 0 <= y && y < kVoxelChunkHeight;
            }
            size_t          computeIndex( int32 x, int32 y, int32 z ) const { return VoxelChunk::computeLocalIndex( x - _originX, y, z - _originZ ); }
            VoxelBlockIndex get( int32 x, int32 y, int32 z ) const { return contains( x, y, z ) ? _listBlock[computeIndex( x, y, z )] : kVoxelAirBlock; }
            /** @brief 청크 안이면 씁니다. 청크 밖은 건너뜁니다. */
            void place( int32 x, int32 y, int32 z, VoxelBlockIndex block )
            {
                if ( contains( x, y, z ) )
                    _listBlock[computeIndex( x, y, z )] = block;
            }
        };

        struct VoxelTerrainInternal
        {
            static constexpr uint32 kTreeSalt    = 0x5bd1e995u;
            static constexpr uint32 kOreSalt     = 0x27d4eb2fu;
            static constexpr int32  kTreeMargin  = 2; ///< 월드 가장자리에서 나무 줄기까지의 거리이자 잎 덩어리의 반경 — 이웃 청크의 이만큼 안 나무가 이 청크에 잎을 걸친다
            static constexpr int32  kTreeSpacing = 3; ///< 이 거리(체비쇼프) 안에는 나무가 둘 서지 않는다

            /** @brief 물가(수면 위 한 칸까지)의 높이면 true 입니다. 모래가 깔리고 나무가 서지 않는다. */
            static bool isBeachHeight( int32 height, const VoxelTerrainRules& settings ) { return settings._waterLevel > 0 && height <= settings._waterLevel + 1; }

            /** @brief 나무가 설 수 있는 기둥이면 그 나무 해시를 돌려줍니다(해시 판정 · 지면이 풀 · 높이 여유 · 월드 가장자리). 이웃 청크를 읽지 않는 순수 함수다. */
            static optional<uint32> findTreeSite( int32 x, int32 z, const VoxelTerrainRules& settings, int32 sizeX, int32 sizeZ )
            {
                const bool bInsideMargin = kTreeMargin <= x && x < sizeX - kTreeMargin && kTreeMargin <= z && z < sizeZ - kTreeMargin;
                if ( bInsideMargin == false )
                    return nullopt;
                const uint32  treeHash = RandomMix::hashCoord( x, z, settings._seed ^ kTreeSalt );
                const float32 roll     = static_cast<float32>( treeHash & 0xffffu ) / 65535.0f;
                if ( roll >= settings._treeChance )
                    return nullopt;
                const int32 groundY = VoxelTerrainRules::computeSurfaceHeight( x, z, settings );
                if ( isBeachHeight( groundY, settings ) || groundY + 8 >= kVoxelChunkHeight )
                    return nullopt; // 모래 위 · 하늘에 닿는 자리에는 서지 않는다
                return treeHash;
            }

            /**
             * @brief 나무 자리 중 이웃 자리(거리 `kTreeSpacing` 안)보다 해시가 크면(같으면 좌표가 큰 쪽) 서고, 그 나무 해시를 돌려줍니다. 서지 않으면 비어 있습니다.
             * @details 생성 순서와 상관없이 같은 나무가 선다. 해시는 줄기 높이도 정한다.
             */
            static optional<uint32> findTreeRoot( int32 x, int32 z, const VoxelTerrainRules& settings, int32 sizeX, int32 sizeZ )
            {
                const optional<uint32> treeHash = findTreeSite( x, z, settings, sizeX, sizeZ );
                if ( treeHash.has_value() == false )
                    return nullopt;
                for ( int32 dz = -kTreeSpacing; dz <= kTreeSpacing; ++dz )
                {
                    for ( int32 dx = -kTreeSpacing; dx <= kTreeSpacing; ++dx )
                    {
                        if ( dx == 0 && dz == 0 )
                            continue;
                        const optional<uint32> otherHash  = findTreeSite( x + dx, z + dz, settings, sizeX, sizeZ );
                        const bool             bOtherWins = otherHash.has_value() && ( *otherHash > *treeHash || ( *otherHash == *treeHash && ( dz > 0 || ( dz == 0 && dx > 0 ) ) ) );
                        if ( bOtherWins )
                            return nullopt;
                    }
                }
                return treeHash;
            }

            /** @brief 나무 하나를 세웁니다. 줄기와 위가 둥근 잎 덩어리로 이루어지며, 잎은 빈 블록에만 놓고 줄기는 잎을 덮는다(어느 나무를 먼저 세워도 같다). */
            static void placeTree( VoxelTerrainChunk& chunk, int32 x, int32 groundY, int32 z, int32 trunkHeight, const VoxelTerrainPalette& blocks )
            {
                const int32 topY = groundY + trunkHeight;
                for ( int32 y = topY - 2; y <= topY + 1; ++y )
                {
                    const int32 radius = ( y <= topY - 1 ) ? kTreeMargin : 1;
                    for ( int32 dz = -radius; dz <= radius; ++dz )
                    {
                        for ( int32 dx = -radius; dx <= radius; ++dx )
                        {
                            const bool bCorner       = MathUtil::abs( dx ) == radius && MathUtil::abs( dz ) == radius;
                            const bool bTrimmedLayer = radius == 1 || y == topY - 2;
                            if ( bCorner && bTrimmedLayer )
                                continue;
                            if ( chunk.get( x + dx, y, z + dz ) == kVoxelAirBlock )
                                chunk.place( x + dx, y, z + dz, blocks._leaves );
                        }
                    }
                }
                for ( int32 y = groundY + 1; y <= topY; ++y )
                {
                    chunk.place( x, y, z, blocks._log );
                }
            }

            /** @brief 기둥에서 가장 높은 단단한 블록의 y 입니다(잎 포함 — 잎 아래 풀은 눈을 맞지 않는다). */
            static optional<int32> findTopSolidY( const VoxelTerrainChunk& chunk, const VoxelBlockCatalog& catalog, int32 x, int32 z )
            {
                for ( int32 y = kVoxelChunkHeight - 1; y >= 0; --y )
                {
                    if ( catalog.isSolid( chunk.get( x, y, z ) ) )
                        return y;
                }
                return nullopt;
            }

            /** @brief 높은 풀 꼭대기의 눈과 돌 속 광석입니다. 광석 해시는 나무와 다른 소금을 섞은 같은 씨앗이다. */
            static void decorate( VoxelTerrainChunk& chunk, const VoxelBlockCatalog& catalog, const VoxelTerrainRules& settings, const VoxelTerrainPalette& blocks )
            {
                for ( int32 z = chunk._originZ; z < chunk._originZ + kVoxelChunkSize; ++z )
                {
                    for ( int32 x = chunk._originX; x < chunk._originX + kVoxelChunkSize; ++x )
                    {
                        const optional<int32> foundTop = findTopSolidY( chunk, catalog, x, z );
                        if ( foundTop.has_value() == false )
                            continue; // 빈 기둥에는 눈도 광석도 없다
                        const int32 topY = *foundTop;
                        if ( topY >= settings._snowHeight && chunk.get( x, topY, z ) == blocks._grass )
                            chunk.place( x, topY, z, blocks._snow );
                        if ( blocks._listOre.empty() )
                            continue;
                        for ( int32 y = 1; y < topY - 3; ++y )
                        {
                            if ( chunk.get( x, y, z ) != blocks._stone )
                                continue;
                            const float32 roll      = RandomMix::toUnitFloat( RandomMix::hashCoord( x, y, z, settings._seed ^ kOreSalt ) );
                            float32       threshold = 0.0f;
                            for ( size_t layerIndex = 0; layerIndex < blocks._listOre.size(); ++layerIndex )
                            {
                                const VoxelOreLayer& layer = settings._listOreLayer[layerIndex];
                                threshold += layer._chance;
                                if ( roll >= threshold )
                                    continue;
                                if ( y < layer._maxHeight )
                                    chunk.place( x, y, z, blocks._listOre[layerIndex] );
                                break;
                            }
                        }
                    }
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    int32 VoxelTerrainRules::computeSurfaceHeight( int32 x, int32 z, const VoxelTerrainRules& settings )
    {
        const float32 noise = ValueNoise::sampleFractal( static_cast<float32>( x ) * settings._noiseScale, static_cast<float32>( z ) * settings._noiseScale,
                                                         settings._seed, settings._octaveCount );
        // 제곱을 취해 낮은 땅을 넓히고 산을 드물게 만든다. 그래서 평지와 물가가 생긴다.
        const int32 height = settings._baseHeight + MathUtil::roundToInt<int32>( noise * noise * 1.6f * static_cast<float32>( settings._heightAmplitude ) );
        return MathUtil::clamp( height, 1, kVoxelChunkHeight - 10 );
    }

    VoxelTerrainReport VoxelTerrainRules::fillChunk( const VoxelWorld& world, const VoxelTerrainRules& settings, int32 chunkX, int32 chunkZ, vector<VoxelBlockIndex>& outBlocks )
    {
        VoxelTerrainReport report;
        report._minHeight                 = kVoxelChunkHeight;
        report._maxHeight                 = 0;
        const VoxelBlockCatalog* pCatalog = world.getCatalog();
        outBlocks.assign( static_cast<size_t>( kVoxelChunkVolume ), kVoxelAirBlock );
        if ( pCatalog == nullptr )
            return report;
        // 카탈로그를 다시 읽으면 번호가 바뀔 수 있어 청크마다 푼다(블록 열 개 남짓의 해시 조회다).
        const optional<VoxelTerrainPalette> palette = resolvePalette( *pCatalog, settings );
        if ( palette.has_value() == false )
            return report;
        const VoxelTerrainPalette& blocks = *palette;
        VoxelTerrainChunk          chunk{ outBlocks, chunkX * kVoxelChunkSize, chunkZ * kVoxelChunkSize };

        for ( int32 z = chunk._originZ; z < chunk._originZ + kVoxelChunkSize; ++z )
        {
            for ( int32 x = chunk._originX; x < chunk._originX + kVoxelChunkSize; ++x )
            {
                const int32 height = computeSurfaceHeight( x, z, settings );
                report._minHeight  = MathUtil::min( report._minHeight, height );
                report._maxHeight  = MathUtil::max( report._maxHeight, height );
                const bool bBeach  = VoxelTerrainInternal::isBeachHeight( height, settings );
                for ( int32 y = 0; y <= height; ++y )
                {
                    VoxelBlockIndex block = blocks._stone;
                    if ( y == 0 )
                        block = blocks._bedrock;
                    else if ( y == height )
                        block = bBeach ? blocks._sand : blocks._grass;
                    else if ( y > height - settings._dirtDepth )
                        block = bBeach ? blocks._sand : blocks._dirt;
                    chunk.place( x, y, z, block );
                }
                for ( int32 y = height + 1; y < settings._waterLevel; ++y )
                {
                    chunk.place( x, y, z, blocks._water );
                }
            }
        }

        // 나무는 지형을 다 채운 뒤에 세운다. 이웃 청크에 줄기가 선 나무도 잎이 이 청크에 걸칠 수 있어 테두리만큼 넓게 본다.
        if ( settings._treeChance > 0.0f )
        {
            const int32 margin = VoxelTerrainInternal::kTreeMargin;
            for ( int32 z = chunk._originZ - margin; z < chunk._originZ + kVoxelChunkSize + margin; ++z )
            {
                for ( int32 x = chunk._originX - margin; x < chunk._originX + kVoxelChunkSize + margin; ++x )
                {
                    const optional<uint32> treeHash = VoxelTerrainInternal::findTreeRoot( x, z, settings, world.getSizeX(), world.getSizeZ() );
                    if ( treeHash.has_value() == false )
                        continue;
                    const int32 trunkHeight = 4 + static_cast<int32>( ( *treeHash >> 16 ) % 3u );
                    VoxelTerrainInternal::placeTree( chunk, x, computeSurfaceHeight( x, z, settings ), z, trunkHeight, blocks );
                    if ( chunk.contains( x, 0, z ) )
                        ++report._treeCount;
                }
            }
        }
        VoxelTerrainInternal::decorate( chunk, *pCatalog, settings, blocks );
        return report;
    }

    optional<VoxelTerrainPalette> VoxelTerrainRules::resolvePalette( const VoxelBlockCatalog& catalog, const VoxelTerrainRules& settings )
    {
        bool       bAllKnown = true;
        const auto resolve   = [&catalog, &bAllKnown]( const CatalogKey<VoxelBlockDef>& block )
        {
            const optional<VoxelBlockIndex> index = catalog.findBlockIndex( block.key() );
            if ( index.has_value() )
                return *index;
            SW_LOG_ERROR_ID( "VoxelTerrain.BlockNotInCatalog", "[Voxel] terrain block '%#' is not in the block catalog - the terrain cannot generate", block.c_str() );
            bAllKnown = false;
            return kVoxelAirBlock;
        };
        VoxelTerrainPalette palette{ resolve( settings._grassBlock ), resolve( settings._dirtBlock ), resolve( settings._stoneBlock ), resolve( settings._sandBlock ), resolve( settings._waterBlock ), resolve( settings._bedrockBlock ), resolve( settings._logBlock ), resolve( settings._leavesBlock ), resolve( settings._snowBlock ), {} };
        palette._listOre.reserve( settings._listOreLayer.size() );
        for ( const VoxelOreLayer& layer : settings._listOreLayer )
        {
            palette._listOre.push_back( resolve( layer._block ) );
        }
        if ( bAllKnown == false )
            return nullopt;
        return palette;
    }

    VoxelChunkGenerator VoxelTerrainRules::makeChunkGenerator( const VoxelTerrainRules& settings )
    {
        // 규칙 사본은 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
        return VoxelChunkGenerator( [pSettings = sw::make_shared<const VoxelTerrainRules>( settings )]( const VoxelWorld& world, int32 chunkX, int32 chunkZ, vector<VoxelBlockIndex>& outBlocks )
        { (void)fillChunk( world, *pSettings, chunkX, chunkZ, outBlocks ); } );
    }
} // namespace sw
