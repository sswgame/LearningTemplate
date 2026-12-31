#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Client/VoxelMesher.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalog.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Feature/World/Voxel/VoxelBlockCatalogTestAccess.h"
#include "Unit/Game/Framework/Kits/Feature/World/Voxel/VoxelWorldTestAccess.h"

SW_TEST_FILE_BEGIN( TestVoxelMesher )

using namespace sw;

namespace
{
    /** @brief 돌(불투명, 칸 3) · 유리(반투명, 칸 5) 카탈로그와 한 변이 @p chunkCount 청크인 월드입니다(공기 생성 훅으로 모든 청크가 올라와 있다). */
    struct VoxelMesherFixture
    {
        VoxelBlockCatalog _catalog;
        VoxelWorld        _world;
        VoxelBlockIndex   _stone{ kVoxelAirBlock };
        VoxelBlockIndex   _glass{ kVoxelAirBlock };

        explicit VoxelMesherFixture( int32 chunkCount = 2 )
            : _stone{ addBlock( "stone", true, 3, 1.0f ) }
        {
            _glass = addBlock( "glass", false, 5, 0.5f );
            SW_REQUIRE_TRUE( _world.initialize( chunkCount, chunkCount, _catalog ) );
            _world.setChunkGenerator( []( const VoxelWorld&, int32, int32, vector<VoxelBlockIndex>& ) {} );
            const int32 totalCount = chunkCount * chunkCount;
            SW_REQUIRE_EQUAL( static_cast<uint32>( totalCount ), _world.updateResidency( 0, 0, chunkCount - 1, totalCount ) );
        }

        VoxelBlockIndex addBlock( const utf8* pID, bool bOpaque, int32 tile, float32 alpha )
        {
            VoxelBlockDef block;
            block._id      = hashed_string( pID );
            block._name    = pID;
            block._bOpaque = bOpaque;
            block._color   = SRGBColor{ 1.0f, 1.0f, 1.0f, alpha };
            for ( int32& faceTile : block._arrFaceTile )
            {
                faceTile = tile;
            }
            return VoxelBlockCatalogTestAccess::addBlock( _catalog, block ).value(); // 픽스처 준비는 성공해야 한다
        }
    };

    /** @brief 면 하나 — (면, 청크 지역 블록 좌표)입니다. */
    struct VoxelFaceCell
    {
        int32 _face{ 0 };
        int32 _x{ 0 };
        int32 _y{ 0 };
        int32 _z{ 0 };

        bool operator<( const VoxelFaceCell& other ) const
        {
            if ( _face != other._face )
                return _face < other._face;
            if ( _x != other._x )
                return _x < other._x;
            if ( _y != other._y )
                return _y < other._y;
            return _z < other._z;
        }
    };

    struct VoxelMesherTestUtil
    {
        /** @brief 인덱스를 펼친 삼각형 목록입니다 — 사각형 하나가 정점 여섯이다. */
        static vector<MeshVertex> expandTriangles( const VoxelChunkMesh::Surface& surface )
        {
            vector<MeshVertex> listVertex;
            listVertex.reserve( surface._listIndex.size() );
            for ( const uint32 index : surface._listIndex )
            {
                listVertex.push_back( surface._listVertex[index] );
            }
            return listVertex;
        }

        /** @brief 씨앗 없는 흩뿌림 — 기둥 · 구멍 · 유리가 섞여 그늘이 고르지 않은 면과 청크 경계 면이 생긴다. */
        static void fillScatterScene( VoxelMesherFixture& fixture )
        {
            for ( int32 z = 0; z < fixture._world.getSizeZ(); ++z )
            {
                for ( int32 x = 0; x < fixture._world.getSizeX(); ++x )
                {
                    SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 2, z, fixture._stone ) );
                    const uint32 hash = ( static_cast<uint32>( x ) * 73856093u ) ^ ( static_cast<uint32>( z ) * 19349663u );
                    if ( hash % 7u == 0u )
                        SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 3, z, fixture._stone ) );
                    if ( hash % 11u == 0u )
                        SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 2, z, kVoxelAirBlock ) );
                    if ( hash % 13u == 0u )
                        SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 4, z, fixture._glass ) );
                }
            }
        }

        static int32   getAxis( const VoxelCoord& coord, int32 axisIndex ) { return axisIndex == 0 ? coord._x : ( axisIndex == 1 ? coord._y : coord._z ); }
        static float32 getAxis( const float3& position, int32 axisIndex ) { return axisIndex == 0 ? position._x : ( axisIndex == 1 ? position._y : position._z ); }

        /**
         * @brief 블록 한 칸짜리 불투명 사각형의 정점 색을 월드 블록에서 따로 계산한 꼭짓점 그늘과 견줘 어긋난 정점 수를 돌려줍니다.
         *        메셔가 볼륨을 어떻게 읽든(좌표 덧셈 · 인덱스 걸음) 그늘이 같아야 한다는 기준이다. 합친 면과 반투명 면은 건너뛰고 본 사각형 수를 @p outCheckedQuads 에 더한다.
         */
        static uint32 countWrongOcclusion( const VoxelWorld& world, int32 chunkX, int32 chunkZ, const VoxelChunkMesh::Surface& surface, uint32& outCheckedQuads )
        {
            const VoxelBlockCatalog& catalog    = *world.getCatalog();
            const auto               isOpaqueAt = [&world, &catalog]( const VoxelCoord& coord )
            {
                const VoxelBlockIndex block = world.getBlock( coord );
                return block != kVoxelAirBlock && catalog.isOpaque( block );
            };
            const vector<MeshVertex> listVertex = expandTriangles( surface );
            VoxelLight               light;
            light.compute( world, chunkX * kVoxelChunkSize - 1, chunkZ * kVoxelChunkSize - 1, kVoxelChunkSize + 2, kVoxelChunkSize + 2 );
            uint32 wrongCount = 0;
            for ( size_t first = 0; first + 6 <= listVertex.size(); first += 6 )
            {
                float3 minPosition = listVertex[first].getPosition();
                float3 maxPosition = minPosition;
                for ( size_t index = first; index < first + 6; ++index )
                {
                    const float3 position = listVertex[index].getPosition();
                    minPosition            = float3{ MathUtil::min( minPosition._x, position._x ), MathUtil::min( minPosition._y, position._y ), MathUtil::min( minPosition._z, position._z ) };
                    maxPosition            = float3{ MathUtil::max( maxPosition._x, position._x ), MathUtil::max( maxPosition._y, position._y ), MathUtil::max( maxPosition._z, position._z ) };
                }
                const int32 face = findFace( listVertex[first].getNormal() );
                if ( face < 0 )
                {
                    ++wrongCount;
                    continue;
                }
                const VoxelCoord normal       = VoxelCoord::getFaceOffset( static_cast<VoxelFace>( face ) );
                bool             bSingleBlock = true;
                for ( int32 axisIndex = 0; axisIndex < 3; ++axisIndex )
                {
                    if ( getAxis( normal, axisIndex ) == 0 && getAxis( maxPosition, axisIndex ) - getAxis( minPosition, axisIndex ) != 1.0f )
                        bSingleBlock = false;
                }
                const VoxelCoord cell{ chunkX * kVoxelChunkSize + static_cast<int32>( minPosition._x ) - ( normal._x > 0 ? 1 : 0 ), static_cast<int32>( minPosition._y ) - ( normal._y > 0 ? 1 : 0 ),
                                       chunkZ * kVoxelChunkSize + static_cast<int32>( minPosition._z ) - ( normal._z > 0 ? 1 : 0 ) };
                if ( bSingleBlock == false || isOpaqueAt( cell ) == false )
                    continue;
                ++outCheckedQuads;
                const VoxelCoord front = cell + normal;
                for ( size_t index = first; index < first + 6; ++index )
                {
                    const MeshVertex& vertex = listVertex[index];
                    VoxelCoord             arrSide[2]{};
                    int32                  sideCount = 0;
                    for ( int32 axisIndex = 0; axisIndex < 3; ++axisIndex )
                    {
                        if ( getAxis( normal, axisIndex ) != 0 )
                            continue;
                        const int32 sign                                                      = getAxis( vertex.getPosition(), axisIndex ) > getAxis( minPosition, axisIndex ) ? 1 : -1;
                        VoxelCoord& step                                                      = arrSide[sideCount++];
                        ( axisIndex == 0 ? step._x : ( axisIndex == 1 ? step._y : step._z ) ) = sign;
                    }
                    const int32   side1      = isOpaqueAt( front + arrSide[0] ) ? 1 : 0;
                    const int32   side2      = isOpaqueAt( front + arrSide[1] ) ? 1 : 0;
                    const int32   corner     = isOpaqueAt( front + arrSide[0] + arrSide[1] ) ? 1 : 0;
                    const int32   level      = ( side1 != 0 && side2 != 0 ) ? 0 : 3 - ( side1 + side2 + corner );
                    const float32 expected   = VoxelMesher::getFaceShade( static_cast<VoxelFace>( face ) ) * VoxelMesher::getOcclusionShade( level ) *
                                             VoxelMesher::getLightShade( light.getLevel( front._x, front._y, front._z ) );
                    const float32 difference = vertex._arrColor[0] - expected;
                    if ( difference > 1.0e-5f || difference < -1.0e-5f )
                        ++wrongCount;
                }
            }
            return wrongCount;
        }

        /** @brief 블록마다 여섯 면을 따로 보던 옛 메셔의 드러난 면 집합입니다(정본 규칙: 공기 옆 · 불투명이 아닌 다른 블록 옆이면 드러난다). */
        static set<VoxelFaceCell> collectExpectedFaces( const VoxelWorld& world, int32 chunkX, int32 chunkZ )
        {
            set<VoxelFaceCell>       uniqueFace;
            const VoxelBlockCatalog& catalog = *world.getCatalog();
            for ( int32 y = 0; y < kVoxelChunkHeight; ++y )
            {
                for ( int32 z = 0; z < kVoxelChunkSize; ++z )
                {
                    for ( int32 x = 0; x < kVoxelChunkSize; ++x )
                    {
                        const VoxelCoord      coord{ chunkX * kVoxelChunkSize + x, y, chunkZ * kVoxelChunkSize + z };
                        const VoxelBlockIndex block = world.getBlock( coord );
                        if ( catalog.findBlock( block ) == nullptr )
                            continue;
                        for ( int32 face = 0; face < kVoxelFaceCount; ++face )
                        {
                            const VoxelBlockIndex neighbor = world.getBlock( coord + VoxelCoord::getFaceOffset( static_cast<VoxelFace>( face ) ) );
                            const bool            bShown   = neighbor == kVoxelAirBlock || ( catalog.isOpaque( neighbor ) == false && neighbor != block );
                            if ( bShown )
                                uniqueFace.insert( VoxelFaceCell{ face, x, y, z } );
                        }
                    }
                }
            }
            return uniqueFace;
        }

        static bool isSameFaces( const set<VoxelFaceCell>& uniqueExpected, const set<VoxelFaceCell>& uniqueActual )
        {
            if ( uniqueExpected.size() != uniqueActual.size() )
                return false;
            for ( const VoxelFaceCell& cell : uniqueExpected )
            {
                if ( ContainerUtil::contains( uniqueActual, cell ) == false )
                    return false;
            }
            return true;
        }

        static int32 findFace( const float3& normal )
        {
            for ( int32 face = 0; face < kVoxelFaceCount; ++face )
            {
                const VoxelCoord offset      = VoxelCoord::getFaceOffset( static_cast<VoxelFace>( face ) );
                const bool       bSameNormal = static_cast<float32>( offset._x ) == normal._x && static_cast<float32>( offset._y ) == normal._y && static_cast<float32>( offset._z ) == normal._z;
                if ( bSameNormal )
                    return face;
            }
            return constant::InvalidIndex::kInt32;
        }

        /**
         * @brief 메시 사각형(정점 여섯)마다 덮는 면을 펼쳐 @p inoutUniqueFace 에 넣습니다. 겹쳐 덮은 면이 있으면 false 입니다.
         *        타일이 늘어나지 않았는지도 봅니다 — 면 안 블록 좌표의 폭 × 높이가 사각형 넓이와 같아야 하고, 타일 칸이 그 자리 블록의 칸이어야 한다.
         */
        static bool collectMeshFaces( const VoxelWorld& world, int32 chunkX, int32 chunkZ, const VoxelChunkMesh::Surface& surface, set<VoxelFaceCell>& inoutUniqueFace,
                                      uint32& outQuadCount )
        {
            const VoxelBlockCatalog& catalog    = *world.getCatalog();
            const vector<MeshVertex> listVertex = expandTriangles( surface );
            for ( size_t first = 0; first + 6 <= listVertex.size(); first += 6 )
            {
                ++outQuadCount;
                float3 minPosition = listVertex[first].getPosition();
                float3 maxPosition = minPosition;
                float2 minUV       = listVertex[first].getUV();
                float2 maxUV       = minUV;
                for ( size_t index = first; index < first + 6; ++index )
                {
                    const MeshVertex& vertex = listVertex[index];
                    minPosition                   = float3{ MathUtil::min( minPosition._x, vertex.getPosition()._x ), MathUtil::min( minPosition._y, vertex.getPosition()._y ),
                                          MathUtil::min( minPosition._z, vertex.getPosition()._z ) };
                    maxPosition                   = float3{ MathUtil::max( maxPosition._x, vertex.getPosition()._x ), MathUtil::max( maxPosition._y, vertex.getPosition()._y ),
                                          MathUtil::max( maxPosition._z, vertex.getPosition()._z ) };
                    minUV                         = float2{ MathUtil::min( minUV._x, vertex.getUV()._x ), MathUtil::min( minUV._y, vertex.getUV()._y ) };
                    maxUV                         = float2{ MathUtil::max( maxUV._x, vertex.getUV()._x ), MathUtil::max( maxUV._y, vertex.getUV()._y ) };
                }
                const int32 face = findFace( listVertex[first].getNormal() );
                if ( face < 0 )
                    return false;
                const VoxelCoord normal = VoxelCoord::getFaceOffset( static_cast<VoxelFace>( face ) );
                const int32      minX   = static_cast<int32>( minPosition._x ) - ( normal._x > 0 ? 1 : 0 );
                const int32      minY   = static_cast<int32>( minPosition._y ) - ( normal._y > 0 ? 1 : 0 );
                const int32      minZ   = static_cast<int32>( minPosition._z ) - ( normal._z > 0 ? 1 : 0 );
                const int32      sizeX  = normal._x != 0 ? 1 : static_cast<int32>( maxPosition._x - minPosition._x );
                const int32      sizeY  = normal._y != 0 ? 1 : static_cast<int32>( maxPosition._y - minPosition._y );
                const int32      sizeZ  = normal._z != 0 ? 1 : static_cast<int32>( maxPosition._z - minPosition._z );
                const float32    area   = static_cast<float32>( sizeX * sizeY * sizeZ );
                if ( ( maxUV._x - minUV._x ) * ( maxUV._y - minUV._y ) != area )
                    return false; // 타일이 블록마다 되풀이되지 않고 늘어났다
                const VoxelBlockDef* pBlock =
                    catalog.findBlock( world.getBlock( chunkX * kVoxelChunkSize + minX, minY, chunkZ * kVoxelChunkSize + minZ ) );
                if ( pBlock == nullptr )
                    return false;
                const int32 tile = pBlock->_arrFaceTile[face];
                if ( static_cast<int32>( minUV._x / VoxelMesher::kTileUVStride ) != tile % catalog.getAtlasColumns() ||
                     static_cast<int32>( minUV._y / VoxelMesher::kTileUVStride ) != tile / catalog.getAtlasColumns() )
                    return false;
                for ( int32 y = minY; y < minY + sizeY; ++y )
                {
                    for ( int32 z = minZ; z < minZ + sizeZ; ++z )
                    {
                        for ( int32 x = minX; x < minX + sizeX; ++x )
                        {
                            if ( inoutUniqueFace.insert( VoxelFaceCell{ face, x, y, z } ).second == false )
                                return false;
                        }
                    }
                }
            }
            return true;
        }
    };
} // namespace

// 그리디 메싱은 면을 합칠 뿐 덮는 표면은 블록마다 면을 내던 메셔와 같아야 한다 — 면 집합이 같고(빠짐 · 겹침 없음), 넓이 합 = 블록 면 수, 타일은 늘지 않는다.
SW_TEST_CASE( VoxelMesherTest, GreedyMeshCoversTheSameFacesAsPerBlockFaces )
{
    VoxelMesherFixture fixture;
    VoxelMesherTestUtil::fillScatterScene( fixture );
    for ( int32 chunkZ = 0; chunkZ < 2; ++chunkZ )
    {
        for ( int32 chunkX = 0; chunkX < 2; ++chunkX )
        {
            const VoxelChunkMesh mesh = VoxelMesher::makeChunkMesh( fixture._world, chunkX, chunkZ );
            set<VoxelFaceCell> uniqueMeshFace;
            uint32             quadCount = 0;
            SW_REQUIRE_TRUE( VoxelMesherTestUtil::collectMeshFaces( fixture._world, chunkX, chunkZ, mesh._opaque, uniqueMeshFace, quadCount ) );
            SW_REQUIRE_TRUE( VoxelMesherTestUtil::collectMeshFaces( fixture._world, chunkX, chunkZ, mesh._translucent, uniqueMeshFace, quadCount ) );
            const set<VoxelFaceCell> uniqueExpected = VoxelMesherTestUtil::collectExpectedFaces( fixture._world, chunkX, chunkZ );
            SW_EXPECT_EQUAL( uniqueExpected.size(), uniqueMeshFace.size() );
            SW_EXPECT_TRUE( VoxelMesherTestUtil::isSameFaces( uniqueExpected, uniqueMeshFace ) );
            SW_EXPECT_TRUE( quadCount < uniqueExpected.size() ); // 합친 면이 있다
        }
    }
}

// 한 칸짜리 불투명 면의 꼭짓점 그늘은 월드 블록에서 따로 센 값과 같다 — 청크 경계 · 여섯 방향 모두(볼륨을 읽는 방식이 바뀌어도 출력이 같다는 기준).
SW_TEST_CASE( VoxelMesherTest, VertexOcclusionMatchesIndependentCount )
{
    VoxelMesherFixture fixture;
    VoxelMesherTestUtil::fillScatterScene( fixture );
    uint32 checkedQuads = 0;
    uint32 wrongCount   = 0;
    for ( int32 chunkZ = 0; chunkZ < 2; ++chunkZ )
    {
        for ( int32 chunkX = 0; chunkX < 2; ++chunkX )
        {
            const VoxelChunkMesh mesh = VoxelMesher::makeChunkMesh( fixture._world, chunkX, chunkZ );
            wrongCount += VoxelMesherTestUtil::countWrongOcclusion( fixture._world, chunkX, chunkZ, mesh._opaque, checkedQuads );
        }
    }
    SW_EXPECT_TRUE( checkedQuads > 100u ); // 흩뿌린 장면에 그늘이 고르지 않은 한 칸 면이 충분히 있다
    SW_EXPECT_EQUAL( uint32( 0 ), wrongCount );
}

/**
 * @brief [VoxelMesherTest] 청크와 여덟 이웃만 든 사본에서 지은 메시는 원본 월드에서 지은 메시와 바이트가 같고, 사본을 뜬 뒤 바뀐 블록에 영향받지 않는다
 * @details 백그라운드 메싱(`VoxelChunkComponent::requestRebuild`)이 이 사본을 읽는다. 이웃이 빠지면 경계 면이 드러나고 광량이 달라진다.
 */
SW_TEST_CASE( VoxelMesherTest, NeighborCopyMeshesLikeTheWorld )
{
    constexpr int32    kChunkCount = 4; // 사본에 들지 않는 청크가 있어야 한다
    VoxelMesherFixture fixture{ kChunkCount };
    VoxelMesherTestUtil::fillScatterScene( fixture );
    const auto isSameSurface = []( const VoxelChunkMesh::Surface& lhs, const VoxelChunkMesh::Surface& rhs )
    {
        return lhs._listIndex == rhs._listIndex && lhs._listVertex.size() == rhs._listVertex.size() &&
               Memory::compare( lhs._listVertex.data(), rhs._listVertex.data(), lhs._listVertex.size() * sizeof( MeshVertex ) ) == 0;
    };
    for ( int32 chunkZ = 0; chunkZ < kChunkCount; ++chunkZ )
    {
        for ( int32 chunkX = 0; chunkX < kChunkCount; ++chunkX )
        {
            VoxelWorld copy;
            fixture._world.copyNeighborChunks( chunkX, chunkZ, copy );
            const VoxelChunkMesh expected = VoxelMesher::makeChunkMesh( fixture._world, chunkX, chunkZ );
            // 원본을 바꾼 뒤에 사본을 메싱한다 — 워커가 도는 동안 게임이 블록을 바꾸는 순서다.
            const VoxelCoord      corner{ chunkX * kVoxelChunkSize, 2, chunkZ * kVoxelChunkSize };
            const VoxelBlockIndex previous = fixture._world.getBlock( corner );
            SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, corner._x, corner._y, corner._z, previous == fixture._stone ? kVoxelAirBlock : fixture._stone ) );
            const VoxelChunkMesh actual  = VoxelMesher::makeChunkMesh( copy, chunkX, chunkZ );
            const VoxelChunkMesh changed = VoxelMesher::makeChunkMesh( fixture._world, chunkX, chunkZ );
            SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, corner._x, corner._y, corner._z, previous ) );
            SW_REQUIRE_FALSE( expected._opaque._listIndex.empty() );
            SW_EXPECT_TRUE( isSameSurface( expected._opaque, actual._opaque ) );
            SW_EXPECT_TRUE( isSameSurface( expected._translucent, actual._translucent ) );
            SW_EXPECT_FALSE( isSameSurface( changed._opaque, actual._opaque ) );
        }
    }
}

// 고른 그늘의 평평한 바닥은 면마다 사각형 하나다 — 블록마다 면을 내면 윗면 256 · 아랫면 256 · 월드 끝 옆면 32 개다.
SW_TEST_CASE( VoxelMesherTest, FlatFloorIsOneQuadPerSide )
{
    // 맨 아래 층이라 아랫면 앞은 월드 밖(광량 15)이다 — 그늘진 바닥이면 광량이 달라 합치지 않는다.
    VoxelMesherFixture fixture;
    for ( int32 z = 0; z < fixture._world.getSizeZ(); ++z )
    {
        for ( int32 x = 0; x < fixture._world.getSizeX(); ++x )
        {
            SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 0, z, fixture._stone ) );
        }
    }
    const VoxelChunkMesh mesh = VoxelMesher::makeChunkMesh( fixture._world, 0, 0 );
    SW_EXPECT_EQUAL( size_t( 4 * 4 ), mesh._opaque._listVertex.size() ); // 위 · 아래 · 월드 끝 -X · -Z
    SW_EXPECT_EQUAL( size_t( 4 * 6 ), mesh._opaque._listIndex.size() );
    SW_EXPECT_TRUE( mesh._translucent._listVertex.empty() );
    // 윗면 사각형의 블록 좌표는 0 ~ 16 이다 — 타일이 16 번 되풀이된다
    bool bFoundTop = false;
    for ( const MeshVertex& vertex : mesh._opaque._listVertex )
    {
        if ( vertex.getNormal()._y <= 0.5f )
            continue;
        bFoundTop            = true;
        const float32 localU = vertex.getUV()._x - 3.0f * VoxelMesher::kTileUVStride;
        SW_EXPECT_TRUE( localU == 0.0f || localU == static_cast<float32>( kVoxelChunkSize ) );
    }
    SW_EXPECT_TRUE( bFoundTop );
}

// 올라오지 않은 이웃 청크는 공기로 읽힌다 — 그 경계 면이 드러난다. 그래서 게임은 상주 반경보다 한 칸 안쪽 청크만 그린다(VoxelGameModeComponent).
SW_TEST_CASE( VoxelMesherTest, MissingNeighborChunkReadsAsAir )
{
    // 맨 아래 층이라 아랫면 앞은 월드 밖(광량 15)이다 — 그늘진 바닥이면 광량이 달라 합치지 않는다.
    VoxelMesherFixture fixture;
    for ( int32 z = 0; z < fixture._world.getSizeZ(); ++z )
    {
        for ( int32 x = 0; x < fixture._world.getSizeX(); ++x )
        {
            SW_REQUIRE_TRUE( VoxelWorldTestAccess::setBlock( fixture._world, x, 0, z, fixture._stone ) );
        }
    }
    (void)fixture._world.updateResidency( 0, 0, 0, 1 ); // (0, 0) 만 남는다
    SW_REQUIRE_EQUAL( uint32( 1 ), fixture._world.getResidentChunkCount() );
    const VoxelChunkMesh mesh = VoxelMesher::makeChunkMesh( fixture._world, 0, 0 );
    SW_EXPECT_EQUAL( size_t( 6 * 6 ), mesh._opaque._listIndex.size() ); // 위 · 아래 · 네 옆면(+X · +Z 는 내려간 이웃 쪽)
}

/** @brief [VoxelMesherTest] 면 밝기는 위 1, 앞뒤(Z) 0.85, 좌우(X) 0.75, 아래 0.6 이다 — 해가 없어도 블록 모서리가 보인다. 마주 보는 옆면은 같은 밝기다. */
SW_TEST_CASE( VoxelMesherTest, FaceShadeDarkensSidesAndBottom )
{
    SW_EXPECT_NEAR( 1.0f, VoxelMesher::getFaceShade( VoxelFace::PositiveY ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.6f, VoxelMesher::getFaceShade( VoxelFace::NegativeY ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.85f, VoxelMesher::getFaceShade( VoxelFace::PositiveZ ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.85f, VoxelMesher::getFaceShade( VoxelFace::NegativeZ ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.75f, VoxelMesher::getFaceShade( VoxelFace::PositiveX ), 1.0e-6f );
    SW_EXPECT_NEAR( 0.75f, VoxelMesher::getFaceShade( VoxelFace::NegativeX ), 1.0e-6f );
}

/**
 * @brief [VoxelMesherTest] voxel_blocks.hlsl 의 kVoxelTileUVStride 가 VoxelMesher::kTileUVStride 와 같다
 * @details 키트 셰이더 상수는 엔진의 셰이더 ↔ C++ 계약(binding_slots.hlsli)에 두지 않는다(엔진이 키트 값을 품게 된다). 그래서 셰이더 글을 읽어 대조한다.
 *          어긋나면 셰이더가 타일 칸과 면 안 블록 좌표를 다른 간격으로 나눠 아틀라스의 엉뚱한 타일을 읽는다.
 */
SW_TEST_CASE( VoxelMesherTest, ShaderTileStrideMatchesMesher )
{
    const AbsolutePath projectRoot = ProcessRoots::get()._project;
    SW_REQUIRE_FALSE( projectRoot.empty() );
    string shaderText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( projectRoot.join( "Content/game/hub/resource/shaders/voxel_craft/voxel_blocks.hlsl" ), shaderText ).has_value() );

    string declaration = "static const float kVoxelTileUVStride = ";
    StringUtil::appendNumber( declaration, VoxelMesher::kTileUVStride, 1 );
    declaration += "f;";
    SW_EXPECT_TRUE_MSG( string_view( shaderText ).find( string_view( declaration ) ) != string_view::npos, declaration.c_str() );
}

SW_TEST_FILE_END()
