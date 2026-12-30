#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelMesher.h"

#include "Core/Container/array.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

namespace sw
{
    namespace
    {
        /** @brief 면 하나의 기하입니다. 원점 셀의 꼭짓점과 두 접선 축(u × v = 노멀)을 가집니다. 꼭짓점 순서 o, o+u, o+u+v, o+v 가 바깥에서 본 앞면 감김 순서입니다. */
        struct VoxelFaceFrame
        {
            VoxelCoord _origin;
            int32      _normalAxis{}; ///< 0 X, 1 Y, 2 Z
            int32      _axisU{};      ///< 접선 u 의 축(양의 방향)
            int32      _axisV{};      ///< 접선 v 의 축(양의 방향)
        };

        /** @brief 청크와 이웃 한 칸 테두리의 블록입니다. 지역 좌표 x · z 는 -1 ~ 16, y 는 -1 ~ 64 이고 월드 밖 · 올라오지 않은 청크는 공기입니다. */
        struct VoxelMesherVolume
        {
            static constexpr int32 kSizeXZ = kVoxelChunkSize + 2;
            static constexpr int32 kSizeY  = kVoxelChunkHeight + 2;

            array<VoxelBlockIndex, static_cast<size_t>( kSizeXZ * kSizeY * kSizeXZ )> _arrBlock;

            static constexpr int32 computeIndex( int32 localX, int32 y, int32 localZ ) { return ( ( y + 1 ) * kSizeXZ + ( localZ + 1 ) ) * kSizeXZ + ( localX + 1 ); }
            /** @brief 축(0 X, 1 Y, 2 Z)을 한 칸 가는 인덱스 걸음입니다. */
            static constexpr int32 computeAxisStride( int32 axisIndex ) { return axisIndex == 0 ? 1 : ( axisIndex == 1 ? kSizeXZ * kSizeXZ : kSizeXZ ); }
        };

        /** @brief 블록 번호마다 미리 찾은 정의와 성질입니다. 메싱 안에서 카탈로그를 다시 찾지 않습니다. */
        struct VoxelMesherBlockTable
        {
            array<const VoxelBlockDef*, 256> _arrDef{};
            array<uint8, 256>                _arrOpaque{};
            array<float4, 256>               _arrLinearColor{}; ///< 블록 색의 선형 값 — 면마다 `toLinear` 를 부르지 않는다
        };

        struct VoxelMesherInternal
        {
            static constexpr float32 kBottomFaceShade    = 0.6f; ///< 면 방향마다의 가짜 음영(윗면이 1)
            static constexpr float32 kFrontBackFaceShade = 0.85f;
            static constexpr float32 kSideFaceShade      = 0.75f;
            static constexpr float32 kOpaqueAlpha        = 0.999f;

            static constexpr VoxelFaceFrame kArrFaceFrame[kVoxelFaceCount] = {
                {{ 1, 0, 0 }, 0, 1, 2}, // +X : Y × Z = X
                {{ 0, 0, 0 }, 0, 2, 1}, // -X : Z × Y = -X
                {{ 0, 1, 0 }, 1, 2, 0}, // +Y : Z × X = Y
                {{ 0, 0, 0 }, 1, 0, 2}, // -Y : X × Z = -Y
                {{ 0, 0, 1 }, 2, 0, 1}, // +Z : X × Y = Z
                {{ 0, 0, 0 }, 2, 1, 0}, // -Z : Y × X = -Z
            };
            static constexpr int32 kArrAxisSize[3] = { kVoxelChunkSize, kVoxelChunkHeight, kVoxelChunkSize };
            /** @brief 꼭짓점 0~3 이 면의 (u, v) 위에서 놓이는 자리 (0,0), (1,0), (1,1), (0,1) 입니다(그늘 마스크와 사각형이 같은 순서를 쓴다). */
            static constexpr int2 kArrCorner[4] = {
                int2{0, 0},
                int2{1, 0},
                int2{1, 1},
                int2{0, 1}
            };

            // 마스크 칸: 비트 31 있음, 비트 17~20 면 앞 칸의 광량, 비트 16 그늘이 고름(합칠 수 있음), 비트 8~15 꼭짓점 그늘 넷(2비트씩), 비트 0~7 블록 번호.
            static constexpr uint32 kLightShift       = 17;
            static constexpr uint32 kLightMask        = 0xfu;
            static constexpr uint32 kMaskPresent      = 1u << 31;
            static constexpr uint32 kMaskUniform      = 1u << 16;
            static constexpr uint32 kByteMask         = 0xffu;
            static constexpr uint32 kOcclusionRepeat  = 0x55u;                 // 2비트 값 하나를 네 꼭짓점에 되풀이한다
            static constexpr uint32 kOcclusionAllOpen = 3u * kOcclusionRepeat; // 네 꼭짓점이 모두 트인 3
            static constexpr int32  kBorder           = 1;                     // 지역 배열이 청크 밖으로 읽는 테두리 폭

            static int32& getMutableAxis( VoxelCoord& coord, int32 axisIndex ) { return axisIndex == 0 ? coord._x : ( axisIndex == 1 ? coord._y : coord._z ); }

            static VoxelCoord unit( int32 axisIndex, int32 length )
            {
                VoxelCoord coord{};
                getMutableAxis( coord, axisIndex ) = length;
                return coord;
            }

            static float3 toFloat3( const VoxelCoord& coord )
            {
                return float3{ static_cast<float32>( coord._x ), static_cast<float32>( coord._y ), static_cast<float32>( coord._z ) };
            }

            /** @brief 청크와 테두리의 블록을 채우고, 청크 안에서 공기가 아닌 블록의 가장 높은 y 에 1 을 더한 높이를 돌려줍니다(없으면 0). 그 위는 면이 없어 메싱이 건너뜁니다. */
            static int32 fillVolume( const VoxelWorld& world, int32 chunkX, int32 chunkZ, VoxelMesherVolume& outVolume )
            {
                // 이웃 청크 아홉 개를 한 번만 찾는다([z + 1][x + 1]). 없는 청크(월드 밖 · 올라오지 않음)는 공기다.
                const VoxelWorld::Chunk* arrChunk[3][3];
                for ( int32 offsetZ = -kBorder; offsetZ <= kBorder; ++offsetZ )
                {
                    for ( int32 offsetX = -kBorder; offsetX <= kBorder; ++offsetX )
                    {
                        arrChunk[offsetZ + kBorder][offsetX + kBorder] = world.findChunk( chunkX + offsetX, chunkZ + offsetZ );
                    }
                }
                int32 solidHeight = 0;
                outVolume._arrBlock.fill( kVoxelAirBlock );
                // y 바깥, z, x 안쪽 — 볼륨과 청크 모두 x 줄이 이어져 있어 한 줄(16칸)을 이어서 옮긴다.
                for ( int32 y = 0; y < kVoxelChunkHeight; ++y )
                {
                    for ( int32 localZ = -kBorder; localZ < kVoxelChunkSize + kBorder; ++localZ )
                    {
                        const int32                     neighborZ = localZ < 0 ? -kBorder : ( localZ >= kVoxelChunkSize ? kBorder : 0 );
                        const int32                     sourceZ   = localZ - neighborZ * kVoxelChunkSize;
                        const VoxelWorld::Chunk* const* arrRow    = arrChunk[neighborZ + kBorder];
                        VoxelBlockIndex* const          pRow      = outVolume._arrBlock.data() + VoxelMesherVolume::computeIndex( -kBorder, y, localZ ); // x = -1 칸
                        if ( arrRow[0] != nullptr )
                            pRow[0] = arrRow[0]->_listBlock[VoxelWorld::Chunk::computeLocalIndex( kVoxelChunkSize - 1, y, sourceZ )];
                        if ( arrRow[2] != nullptr )
                            pRow[kVoxelChunkSize + kBorder] = arrRow[2]->_listBlock[VoxelWorld::Chunk::computeLocalIndex( 0, y, sourceZ )];
                        if ( arrRow[1] == nullptr )
                            continue;
                        const VoxelBlockIndex* const pSource = arrRow[1]->_listBlock.data() + VoxelWorld::Chunk::computeLocalIndex( 0, y, sourceZ );
                        bool                         bSolid  = false;
                        for ( int32 localX = 0; localX < kVoxelChunkSize; ++localX )
                        {
                            pRow[localX + kBorder] = pSource[localX];
                            bSolid                 = bSolid || pSource[localX] != kVoxelAirBlock;
                        }
                        if ( bSolid && neighborZ == 0 )
                            solidHeight = y + 1; // y 가 오름차순이라 마지막으로 찾은 줄이 가장 높다
                    }
                }
                return solidHeight;
            }

            static void fillBlockTable( const VoxelBlockCatalog& catalog, VoxelMesherBlockTable& outTable )
            {
                const vector<VoxelBlockDef>& listBlock = catalog.getBlocks();
                for ( size_t index = 0; index < listBlock.size() && index + 1 < outTable._arrDef.size(); ++index )
                {
                    outTable._arrDef[index + 1]         = &listBlock[index];
                    outTable._arrOpaque[index + 1]      = listBlock[index]._bOpaque != SW_FALSE ? 1 : 0;
                    outTable._arrLinearColor[index + 1] = listBlock[index]._color.toLinear(); // 정점 색은 셰이더가 선형으로 곱한다
                }
            }

            /** @brief 면이 드러나는지 확인합니다. 이웃이 공기이면 드러나고, 불투명이면 가리고, 같은 반투명 블록(물 옆의 물)이면 가립니다. */
            static bool isFaceVisible( const VoxelMesherBlockTable& table, VoxelBlockIndex block, VoxelBlockIndex neighborBlock )
            {
                if ( neighborBlock == kVoxelAirBlock )
                    return true;
                if ( table._arrOpaque[neighborBlock] != 0 )
                    return false;
                return neighborBlock != block;
            }

            /** @brief 꼭짓점 그늘 단계(0~3)입니다. 옆 둘이 다 막히면 모서리와 상관없이 0입니다. */
            static int32 computeOcclusion( int32 side1, int32 side2, int32 corner )
            {
                if ( side1 != 0 && side2 != 0 )
                    return 0;
                return 3 - ( side1 + side2 + corner );
            }

            /** @brief 면 하나의 마스크 칸을 만듭니다. 불투명 블록만 꼭짓점 그늘을 셉니다(반투명은 모두 트인 3). */
            static uint32 makeMaskCell( const VoxelBlockIndex* pFront, const VoxelMesherBlockTable& table, VoxelBlockIndex block, int32 strideU, int32 strideV )
            {
                // pFront 는 면 바로 앞 칸이다.
                uint32 occlusionBits = kOcclusionAllOpen;
                if ( table._arrOpaque[block] != 0 )
                {
                    occlusionBits = 0;
                    for ( int32 cornerIndex = 0; cornerIndex < 4; ++cornerIndex )
                    {
                        const int32 sideU = ( kArrCorner[cornerIndex]._x * 2 - 1 ) * strideU;
                        const int32 sideV = ( kArrCorner[cornerIndex]._y * 2 - 1 ) * strideV;
                        const int32 level = computeOcclusion( table._arrOpaque[pFront[sideU]], table._arrOpaque[pFront[sideV]], table._arrOpaque[pFront[sideU + sideV]] );
                        occlusionBits |= static_cast<uint32>( level ) << ( cornerIndex * 2 );
                    }
                }
                const bool bUniform = occlusionBits == ( occlusionBits & 3u ) * kOcclusionRepeat;
                return kMaskPresent | ( bUniform ? kMaskUniform : 0u ) | ( occlusionBits << 8 ) | static_cast<uint32>( block );
            }

            /**
             * @brief 면 안 블록 좌표(u, v)입니다. 옆면은 위쪽이 v 0이어서 텍스처의 윗줄이 블록의 위쪽이 되고, 윗면과 아랫면은 X 가 u, Z 가 v 입니다.
             *        @p corner 는 사각형 원점 셀 기준 꼭짓점, @p extent 는 사각형이 덮는 축마다의 블록 수입니다(합친 면이면 1 보다 크다).
             */
            static float2 computeCornerLocalUV( VoxelFace face, const VoxelCoord& corner, const VoxelCoord& extent )
            {
                if ( face == VoxelFace::PositiveY || face == VoxelFace::NegativeY )
                    return float2{ static_cast<float32>( corner._x ), static_cast<float32>( corner._z ) };
                // 바깥에서 볼 때 u 가 오른쪽으로 늘어나게 한다. 글자와 무늬가 거울에 비친 것처럼 뒤집히지 않게 하려는 것이다.
                int32 u = 0;
                if ( face == VoxelFace::PositiveX )
                    u = extent._z - corner._z;
                else if ( face == VoxelFace::NegativeX )
                    u = corner._z;
                else if ( face == VoxelFace::PositiveZ )
                    u = corner._x;
                else
                    u = extent._x - corner._x;
                return float2{ static_cast<float32>( u ), static_cast<float32>( extent._y - corner._y ) };
            }

            /** @brief 사각형 하나(원점 셀 @p base 에서 u 축으로 @p width, v 축으로 @p height 블록)를 삼각형 둘로 냅니다. 좌표는 청크 지역 좌표입니다. */
            static void appendQuad( const VoxelBlockCatalog& catalog, const VoxelBlockDef& block, const float4& linear, VoxelFace face, const VoxelCoord& base, int32 width, int32 height,
                                    uint32 occlusionBits, int32 lightLevel, vector<MeshBuildVertex>& outList )
            {
                const VoxelFaceFrame& frame     = kArrFaceFrame[static_cast<int32>( face )];
                const VoxelCoord      normal    = VoxelCoord::getFaceOffset( face );
                const VoxelCoord      extent    = VoxelCoord{ 1, 1, 1 } + unit( frame._axisU, width - 1 ) + unit( frame._axisV, height - 1 );
                const int32           tile      = block._arrFaceTile[static_cast<int32>( face )];
                const int32           atlasRow  = tile / catalog.getAtlasColumns();
                const float2          tileBase  = float2{ static_cast<float32>( tile % catalog.getAtlasColumns() ) * VoxelMesher::kTileUVStride,
                                                          static_cast<float32>( atlasRow ) * VoxelMesher::kTileUVStride };
                const float32         faceShade = VoxelMesher::getFaceShade( face ) * VoxelMesher::getLightShade( lightLevel );

                MeshBuildVertex arrVertex[4];
                int32           arrOcclusion[4];
                for ( int32 cornerIndex = 0; cornerIndex < 4; ++cornerIndex )
                {
                    arrOcclusion[cornerIndex]     = static_cast<int32>( ( occlusionBits >> ( cornerIndex * 2 ) ) & 3u );
                    const VoxelCoord cornerOffset = frame._origin + unit( frame._axisU, kArrCorner[cornerIndex]._x * width ) + unit( frame._axisV, kArrCorner[cornerIndex]._y * height );
                    const float32    shade        = faceShade * VoxelMesher::getOcclusionShade( arrOcclusion[cornerIndex] );
                    MeshBuildVertex& vertex       = arrVertex[cornerIndex];
                    vertex._position              = toFloat3( base + cornerOffset );
                    vertex._normal                = toFloat3( normal );
                    vertex._uv                    = tileBase + computeCornerLocalUV( face, cornerOffset, extent );
                    vertex._color                 = float4{ linear._x * shade, linear._y * shade, linear._z * shade, linear._w };
                }
                // 그늘이 0-2 대각선 쪽으로 쏠렸으면 1-3 대각선으로 자른다. 순환 순서라 감김 방향은 그대로이다.
                const int32     firstCorner           = ( arrOcclusion[0] + arrOcclusion[2] < arrOcclusion[1] + arrOcclusion[3] ) ? 1 : 0;
                constexpr int32 kArrTriangleCorner[6] = { 0, 1, 2, 0, 2, 3 };
                for ( const int32 corner : kArrTriangleCorner )
                {
                    outList.push_back( arrVertex[( corner + firstCorner ) % 4] );
                }
            }

            /** @brief 한 방향의 면을 평면마다 마스크로 모아 합칩니다. 고른 그늘의 칸은 u 로 먼저 늘이고 v 로 줄째 늘입니다. */
            static void meshFaceDirection( const VoxelBlockCatalog& catalog, const VoxelMesherVolume& volume, const VoxelMesherBlockTable& table, const VoxelLight& light,
                                           const VoxelCoord& chunkOrigin, VoxelFace face, int32 solidHeight, VoxelChunkMesh& outMesh )
            {
                const VoxelFaceFrame& frame  = kArrFaceFrame[static_cast<int32>( face )];
                const VoxelCoord      normal = VoxelCoord::getFaceOffset( face );
                // 면마다 축별 인덱스 걸음을 한 번 정해 칸마다 좌표 덧셈 · 축 분기를 하지 않는다.
                const int32                  strideU     = VoxelMesherVolume::computeAxisStride( frame._axisU );
                const int32                  strideV     = VoxelMesherVolume::computeAxisStride( frame._axisV );
                const int32                  strideSlice = VoxelMesherVolume::computeAxisStride( frame._normalAxis );
                const int32                  normalStep  = strideSlice * ( normal._x + normal._y + normal._z ); // 노멀은 축 단위 벡터다
                const VoxelBlockIndex* const pOrigin     = volume._arrBlock.data() + VoxelMesherVolume::computeIndex( 0, 0, 0 );
                // y 축(1)은 가장 높은 블록까지만 훑는다 — 그 위는 모두 공기라 면이 없다.
                const auto axisExtent = [solidHeight]( int32 axisIndex )
                { return axisIndex == 1 ? solidHeight : kArrAxisSize[axisIndex]; };
                const int32 sizeU = axisExtent( frame._axisU );
                const int32 sizeV = axisExtent( frame._axisV );
                // 마스크 칸 번호(곱하기 전에 size_t 로 넓힌다)
                const auto maskIndex = [sizeU]( int32 v, int32 u )
                { return static_cast<size_t>( v ) * static_cast<size_t>( sizeU ) + static_cast<size_t>( u ); };
                array<uint32, static_cast<size_t>( kVoxelChunkSize * kVoxelChunkHeight )> arrMask;
                for ( int32 slice = 0; slice < axisExtent( frame._normalAxis ); ++slice )
                {
                    bool bAnyFace = false;
                    for ( int32 v = 0; v < sizeV; ++v )
                    {
                        for ( int32 u = 0; u < sizeU; ++u )
                        {
                            const VoxelBlockIndex* const pBlock   = pOrigin + ( static_cast<ptrdiff_t>( slice ) * strideSlice + static_cast<ptrdiff_t>( u ) * strideU + static_cast<ptrdiff_t>( v ) * strideV );
                            const VoxelBlockIndex        block    = *pBlock;
                            uint32&                      cell     = arrMask[maskIndex( v, u )];
                            const bool                   bVisible = table._arrDef[block] != nullptr && isFaceVisible( table, block, pBlock[normalStep] );
                            cell                                  = bVisible ? makeMaskCell( pBlock + normalStep, table, block, strideU, strideV ) : 0u;
                            if ( bVisible )
                            {
                                // 광원 블록의 면은 앞 칸보다 어둡지 않다.
                                const VoxelCoord front = chunkOrigin + unit( frame._normalAxis, slice ) + unit( frame._axisU, u ) + unit( frame._axisV, v ) + normal;
                                const int32      level = MathUtil::max( static_cast<int32>( light.getLevel( front._x, front._y, front._z ) ), table._arrDef[block]->_light );
                                cell |= static_cast<uint32>( level ) << kLightShift;
                            }
                            bAnyFace = bAnyFace || bVisible;
                        }
                    }
                    if ( bAnyFace == false )
                        continue;
                    for ( int32 v = 0; v < sizeV; ++v )
                    {
                        for ( int32 u = 0; u < sizeU; ++u )
                        {
                            const uint32 cell = arrMask[maskIndex( v, u )];
                            if ( cell == 0u )
                                continue;
                            int32 width  = 1;
                            int32 height = 1;
                            if ( ( cell & kMaskUniform ) != 0u )
                            {
                                while ( u + width < sizeU && arrMask[maskIndex( v, u + width )] == cell )
                                {
                                    ++width;
                                }
                                for ( bool bRowMatches = true; v + height < sizeV && bRowMatches; )
                                {
                                    for ( int32 step = 0; step < width && bRowMatches; ++step )
                                    {
                                        bRowMatches = arrMask[maskIndex( v + height, u + step )] == cell;
                                    }
                                    if ( bRowMatches )
                                        ++height;
                                }
                            }
                            for ( int32 row = 0; row < height; ++row )
                            {
                                for ( int32 step = 0; step < width; ++step )
                                {
                                    arrMask[maskIndex( v + row, u + step )] = 0u;
                                }
                            }
                            const VoxelBlockIndex    blockIndex = static_cast<VoxelBlockIndex>( cell & kByteMask );
                            const VoxelBlockDef&     block      = *table._arrDef[blockIndex];
                            vector<MeshBuildVertex>& outList    = block._color._a < kOpaqueAlpha ? outMesh._listTranslucentVertex : outMesh._listOpaqueVertex;
                            const VoxelCoord         base       = unit( frame._normalAxis, slice ) + unit( frame._axisU, u ) + unit( frame._axisV, v );
                            const int32              lightLevel = static_cast<int32>( ( cell >> kLightShift ) & kLightMask );
                            appendQuad( catalog, block, table._arrLinearColor[blockIndex], face, base, width, height, ( cell >> 8 ) & kByteMask, lightLevel, outList );
                        }
                    }
                }
            }
        };

        static_assert( VoxelMesher::kTileUVStride > static_cast<float32>( kVoxelChunkHeight ), "the tile stride must exceed the longest merged face" );
    } // namespace

    float32 VoxelMesher::getFaceShade( VoxelFace face )
    {
        switch ( face )
        {
            case VoxelFace::PositiveY:
                return 1.0f;
            case VoxelFace::NegativeY:
                return VoxelMesherInternal::kBottomFaceShade;
            case VoxelFace::PositiveZ:
            case VoxelFace::NegativeZ:
                return VoxelMesherInternal::kFrontBackFaceShade;
            case VoxelFace::PositiveX:
            case VoxelFace::NegativeX:
                return VoxelMesherInternal::kSideFaceShade;
        }
        return 1.0f;
    }

    float32 VoxelMesher::getLightShade( int32 lightLevel )
    {
        constexpr float32 kDarkShade = 0.08f;
        const float32     ratio      = static_cast<float32>( MathUtil::clamp( lightLevel, 0, static_cast<int32>( VoxelLight::kMaxLevel ) ) ) / static_cast<float32>( VoxelLight::kMaxLevel );
        return kDarkShade + ( 1.0f - kDarkShade ) * ratio * ratio; // 제곱 곡선이라 횃불 가장자리가 마인크래프트처럼 빨리 어두워진다
    }

    float32 VoxelMesher::getOcclusionShade( int32 occlusionLevel )
    {
        constexpr float32 kArrShade[4] = { 0.45f, 0.65f, 0.82f, 1.0f };
        return kArrShade[MathUtil::clamp( occlusionLevel, 0, 3 )];
    }

    void VoxelMesher::fillChunkMesh( const VoxelWorld& world, int32 chunkX, int32 chunkZ, VoxelChunkMesh& outMesh )
    {
        SW_PROFILE_SCOPE( "GT.VoxelMesher.fillChunkMesh" ); // 감사 K-12 전후 비교 — 청크 하나 메싱 시간
        outMesh.clear();
        const VoxelBlockCatalog* pCatalog = world.getCatalog();
        if ( pCatalog == nullptr || world.findChunk( chunkX, chunkZ ) == nullptr )
            return;
        VoxelMesherVolume volume;
        const int32       solidHeight = VoxelMesherInternal::fillVolume( world, chunkX, chunkZ, volume );
        if ( solidHeight == 0 )
            return; // 청크 안이 모두 공기다
        VoxelMesherBlockTable table;
        VoxelMesherInternal::fillBlockTable( *pCatalog, table );
        const VoxelCoord chunkOrigin{ chunkX * kVoxelChunkSize, 0, chunkZ * kVoxelChunkSize };
        VoxelLight       light;
        light.compute( world, chunkOrigin._x - 1, chunkOrigin._z - 1, kVoxelChunkSize + 2, kVoxelChunkSize + 2 ); // 면 앞 칸은 청크 밖 한 칸까지다
        for ( int32 faceIndex = 0; faceIndex < kVoxelFaceCount; ++faceIndex )
        {
            VoxelMesherInternal::meshFaceDirection( *pCatalog, volume, table, light, chunkOrigin, static_cast<VoxelFace>( faceIndex ), solidHeight, outMesh );
        }
        SW_PROFILE_COUNT( "GT.VoxelMesher.vertices", outMesh._listOpaqueVertex.size() + outMesh._listTranslucentVertex.size() );
    }
} // namespace sw
