#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavClusterGraph.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Recast/RecastNavMesh.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRecastNavMesh )

using namespace sw;

namespace
{
    /** @brief Detour 가 타일 끼우기에서 지는 길(할당 실패)을 지나가는 테스트 창구입니다. */
    struct RecastNavMeshTestAccess
    {
        static constexpr const utf8* kFailingTileAddCountField = "_failingTileAddCount";

        static void failTileAdds( INavMesh& navMesh, uint32 count ) { test::ReflectedFieldRead::write<uint32>( static_cast<RecastNavMesh&>( navMesh ), kFailingTileAddCountField, count ); }
    };

    struct RecastNavMeshTestUtil
    {
        /** @brief 에이전트 종류 하나 · 영역 하나의 설정입니다. 타일 한 변은 `_tileSize * _cellSize`(기본 48 × 0.2 = 9.6 m)입니다. */
        static NavMeshSettings makeSettings( NavAgentTypeDef& outAgentType, NavObstacleMode obstacleMode )
        {
            NavMeshSettings settings                 = test::NavTestSettings::makeSingleAgent();
            settings._listAgentType[0]._obstacleMode = obstacleMode;
            outAgentType                             = settings._listAgentType[0];
            return settings;
        }

        /** @brief 가로 @p tileCountX × 세로 @p tileCountZ 타일이 되는 경계입니다(한 변을 타일 크기보다 조금 작게 잡아 올림이 정확히 그 수가 되게). */
        static AABB makeBounds( const NavAgentTypeDef& agentType, int32 tileCountX, int32 tileCountZ )
        {
            const float32 tileWorldSize = static_cast<float32>( agentType._tileSize ) * agentType._cellSize;
            return AABB{
                float3{                                                     0.0f, 0.0f,                                                      0.0f},
                float3{static_cast<float32>( tileCountX ) * tileWorldSize - 1.0f, 1.0f, static_cast<float32>( tileCountZ ) * tileWorldSize - 1.0f}
            };
        }

        // Detour 1.6.0 의 바이트 배치(`dtMeshHeader` · `dtPoly` · `dtTileCacheLayerHeader`)에서 케이스가 깨는 칸의 자리입니다. 엔진 밖 헤더라 테스트는 자리로만 안다.
        static constexpr size_t kTileXOffset           = 8;   ///< `dtMeshHeader::x`
        static constexpr size_t kTilePolyCountOffset   = 24;  ///< `dtMeshHeader::polyCount`
        static constexpr size_t kTileVertexCountOffset = 28;  ///< `dtMeshHeader::vertCount`
        static constexpr size_t kTileHeaderBytes       = 100; ///< `sizeof( dtMeshHeader )` — 뒤에 꼭짓점(float 셋씩), 폴리곤이 잇는다
        static constexpr size_t kPolyFirstVertexOffset = 4;   ///< `dtPoly::verts[0]`(앞은 `firstLink`)
        static constexpr size_t kFirstLayerOffset      = 16;  ///< 층 묶음에서 첫 층 머리의 자리(묶음 표 · 판 · 층 수 · 층 크기 뒤)
        static constexpr size_t kLayerTileXOffset      = 8;   ///< `dtTileCacheLayerHeader::tx`
        static constexpr size_t kLayerWidthOffset      = 48;  ///< `dtTileCacheLayerHeader::width`(다음 바이트가 `height`)
        static constexpr size_t kLayerHeaderBytes      = 56;  ///< `sizeof( dtTileCacheLayerHeader )` — 뒤에 높이 · 영역 · 연결 격자가 잇는다

        /** @brief @p bytes 의 @p offset 자리 int32(호스트 바이트)입니다. 밖이면 0 입니다. */
        static int32 readInt32( const vector<uint8>& bytes, size_t offset )
        {
            int32 value = 0;
            if ( offset + sizeof( int32 ) <= bytes.size() )
                Memory::copy( &value, bytes.data() + offset, sizeof( int32 ) );
            return value;
        }
        /** @brief @p inoutBytes 의 @p offset 자리에 int32 @p value 를 씁니다. 밖이면 쓰지 않습니다. */
        static void writeInt32( vector<uint8>& inoutBytes, size_t offset, int32 value )
        {
            if ( offset + sizeof( int32 ) <= inoutBytes.size() )
                Memory::copy( inoutBytes.data() + offset, &value, sizeof( int32 ) );
        }

        /** @brief 평행사변형 면(@p corner 에서 @p edgeU · @p edgeV)을 변마다 @p divisionCount 로 나눈 삼각형들로 더합니다. 나눔 수가 달라도 네 모서리는 비트까지 같다. */
        static bool addSheet( NavMeshGeometry& geometry, const float3& corner, const float3& edgeU, const float3& edgeV, uint32 divisionCount )
        {
            vector<MeshVertex> listVertex;
            vector<uint32>     listIndex;
            for ( uint32 row = 0; row <= divisionCount; ++row )
            {
                for ( uint32 column = 0; column <= divisionCount; ++column )
                {
                    const float32 ratioU = static_cast<float32>( column ) / static_cast<float32>( divisionCount );
                    const float32 ratioV = static_cast<float32>( row ) / static_cast<float32>( divisionCount );
                    listVertex.push_back( MeshVertex::make( corner + edgeU * ratioU + edgeV * ratioV, float3{ 0.0f, 1.0f, 0.0f }, float2{} ) );
                    if ( row == divisionCount || column == divisionCount )
                        continue;
                    const uint32 corner00 = row * ( divisionCount + 1 ) + column;
                    const uint32 corner01 = corner00 + divisionCount + 1;
                    for ( const uint32 index : { corner00, corner01, corner01 + 1, corner00, corner01 + 1, corner00 + 1 } )
                    {
                        listIndex.push_back( index );
                    }
                }
            }
            return geometry.addTriangles( listVertex, listIndex.data(), static_cast<uint32>( listIndex.size() ), float4x4{}, 0 );
        }

        /** @brief 바닥 상자 하나를 구운 내비메시와 그 첫 타일(다시 베이크 모드는 Detour 타일, 장애물 캐시 모드는 층 묶음)입니다. 굽지 못했으면 폴리곤 수가 0 입니다. */
        struct BakedFloor
        {
            unique_ptr<INavMesh> _pNavMesh;
            NavTileData          _tile;
            uint32               _polygonCount;

            explicit BakedFloor( NavObstacleMode obstacleMode )
                : _pNavMesh{ NavMeshBackend::createNavMesh() }
                , _tile{}
                , _polygonCount{ 0 }
            {
                NavAgentTypeDef       agentType;
                const NavMeshSettings settings = makeSettings( agentType, obstacleMode );
                NavMeshGeometry       geometry;
                const bool            bBaked = _pNavMesh != nullptr && geometry.addBox( float3{ 3.0f, 0.5f, 3.0f }, float4x4::makeTranslation( float3{ 3.0f, 0.0f, 3.0f } ), 0 ) &&
                                               _pNavMesh->initialize( agentType, settings, NavMeshAsset::computeBakeBounds( geometry ) ) && NavMeshAsset::bakeAllTiles( *_pNavMesh, geometry );
                vector<NavTileData>   listTile;
                if ( bBaked )
                    _pNavMesh->collectTiles( listTile );
                SW_EXPECT_TRUE( listTile.empty() == false );
                if ( listTile.empty() )
                    return;
                _tile         = listTile[0];
                _polygonCount = _pNavMesh->getPolygonCount();
            }
        };
    };
    using Util = RecastNavMeshTestUtil;
} // namespace

/**
 * @brief [RecastNavMeshTest] 타일 자리가 2^14 를 넘는 월드도 선다 — 32 비트 폴리 참조(타일 · 폴리 22 비트)는 16384 자리에서 초기화를 거절했다(감사 S-6).
 *        다시 굽기 모드 160 × 128 = 20480 타일, 장애물 캐시 모드 128 × 64 = 8192 타일(층 4 개라 자리 32768).
 */
SW_TEST_CASE( RecastNavMeshTest, LargeGridFitsPolyRef )
{
    NavAgentTypeDef       rebakeAgent;
    const NavMeshSettings rebakeSettings = Util::makeSettings( rebakeAgent, NavObstacleMode::RebakeTiles );
    unique_ptr<INavMesh>  pRebake        = NavMeshBackend::createNavMesh();
    SW_REQUIRE_NOT_NULL( pRebake );
    SW_REQUIRE_TRUE( pRebake->initialize( rebakeAgent, rebakeSettings, Util::makeBounds( rebakeAgent, 160, 128 ) ) );
    SW_EXPECT_EQUAL( 20480, pRebake->getTileGrid().getTileCount() );

    NavAgentTypeDef       cacheAgent;
    const NavMeshSettings cacheSettings = Util::makeSettings( cacheAgent, NavObstacleMode::TileCache );
    unique_ptr<INavMesh>  pCache        = NavMeshBackend::createNavMesh();
    SW_REQUIRE_NOT_NULL( pCache );
    SW_REQUIRE_TRUE( pCache->initialize( cacheAgent, cacheSettings, Util::makeBounds( cacheAgent, 128, 64 ) ) );
    SW_EXPECT_EQUAL( 8192, pCache->getTileGrid().getTileCount() );
}

/** @brief [RecastNavMeshTest] 쿠킹본 백엔드 판은 폴리 참조 폭(64)을 싣는다 — 32 비트 참조로 구운 옛 판(Detour 판 7 그대로)과 같으면 옛 타일 바이트를 그대로 읽는다 */
SW_TEST_CASE( RecastNavMeshTest, BackendFormatCarriesPolyRefWidth )
{
    constexpr uint32 kOldPolyRef32Version = 7; // 64 비트 참조 전의 판(`DT_NAVMESH_VERSION`)
    SW_EXPECT_NOT_EQUAL( kOldPolyRef32Version, NavMeshBackend::getBackendFormatVersion() );
    SW_EXPECT_EQUAL( 64u, NavMeshBackend::getBackendFormatVersion() % 1000u );
}

/** @brief [RecastNavMeshTest] 결함: 초기화 전 내비메시의 대략 그래프 짓기가 결과 없이 끝나 쿠킹이 빈 그래프를 실었다 — 이제 false 를 돌려준다 */
SW_TEST_CASE( RecastNavMeshTest, ClusterGraphOfUninitializedNavMeshFails )
{
    unique_ptr<INavMesh> pNavMesh = NavMeshBackend::createNavMesh();
    SW_REQUIRE_NOT_NULL( pNavMesh );
    NavClusterGraph graph;
    SW_EXPECT_FALSE( pNavMesh->collectClusterGraph( graph ) );
    SW_EXPECT_TRUE( graph.isEmpty() );
}

/**
 * @brief [RecastNavMeshTest] 같은 면을 큰 삼각형 둘로 구운 타일과 촘촘한 삼각형 수만 개로 구운 타일은 바이트까지 같다
 * @details 큰 삼각형은 모두 Recast 의 복셀화(`rcRasterizeTriangle`)를 지나고 촘촘한 것은 대부분 한 칸 빠른 길을 지난다. 면은 바닥(타일 둘에 걸친다) · 경사로 · 세운 벽이다.
 *          경사로는 높이장 칸 경계에서의 높이가 `_cellHeight` 배수에서 떨어지게 놓았다 — 배수에 걸치면 자르기의 반올림이 두 나눔에서 다른 칸으로 갈 수 있다.
 *          변이: 빠른 길이 높이 범위 · 칸 번호 · 영역 가운데 하나를 틀리거나 칸을 넘는 삼각형까지 받으면 바이트가 다르다.
 */
SW_TEST_CASE( RecastNavMeshTest, FinelyTessellatedSurfaceBakesTheSameTiles )
{
    NavAgentTypeDef       agentType;
    const NavMeshSettings settings         = Util::makeSettings( agentType, NavObstacleMode::RebakeTiles );
    const uint32          arrDivision[2]   = { 1, 160 };
    vector<NavTileData>   arrListTile[2];
    for ( size_t caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        const uint32    division = arrDivision[caseIndex];
        NavMeshGeometry geometry;
        SW_REQUIRE_TRUE( Util::addSheet( geometry, float3{ 0.0f, 0.0f, 0.0f }, float3{ 11.0f, 0.0f, 0.0f }, float3{ 0.0f, 0.0f, 5.0f }, division ) );
        SW_REQUIRE_TRUE( Util::addSheet( geometry, float3{ 2.07f, 0.53f, 2.07f }, float3{ 6.0f, 1.5f, 0.0f }, float3{ 0.0f, 0.0f, 2.5f }, division ) );
        SW_REQUIRE_TRUE( Util::addSheet( geometry, float3{ 9.13f, 0.53f, 1.07f }, float3{ 0.0f, 0.0f, 3.0f }, float3{ 0.0f, 1.6f, 0.0f }, division ) );
        const unique_ptr<INavMesh> pNavMesh = NavMeshBackend::createNavMesh();
        SW_REQUIRE_NOT_NULL( pNavMesh );
        SW_REQUIRE_TRUE( pNavMesh->initialize( agentType, settings, NavMeshAsset::computeBakeBounds( geometry ) ) );
        SW_REQUIRE_TRUE( NavMeshAsset::bakeAllTiles( *pNavMesh, geometry ) );
        SW_EXPECT_TRUE( pNavMesh->getPolygonCount() > 0u );
        pNavMesh->collectTiles( arrListTile[caseIndex] );
    }
    SW_REQUIRE_TRUE( arrListTile[0].size() >= 2u );
    SW_REQUIRE_EQUAL( arrListTile[0].size(), arrListTile[1].size() );
    for ( size_t tileIndex = 0; tileIndex < arrListTile[0].size(); ++tileIndex )
    {
        SW_EXPECT_EQUAL( arrListTile[0][tileIndex]._tileX, arrListTile[1][tileIndex]._tileX );
        SW_EXPECT_EQUAL( arrListTile[0][tileIndex]._tileZ, arrListTile[1][tileIndex]._tileZ );
        SW_EXPECT_TRUE( arrListTile[0][tileIndex]._bytes == arrListTile[1][tileIndex]._bytes );
    }
}

/**
 * @brief [RecastNavMeshTest] 결함: 거절된 타일 바이트를 끼우면 옛 타일을 먼저 빼서 그 자리가 "경로 없음" 으로 남았다(장애물 캐시는 앞 층이 반쯤 남았다)
 *        — 다시 베이크 · 장애물 캐시 모두 실패해도 옛 타일의 폴리곤이 그대로다
 */
SW_TEST_CASE( RecastNavMeshTest, RejectedTileKeepsTheOldTile )
{
    // 표가 깨진 바이트는 이제 Detour 에 닿기 전에 걸린다(`TileBytesMalformed` · `NavTileBytesNot`) — 옛 타일을 빼지 않는다.
    SW_EXPECT_LOG( "RecastNavMesh.TileBytesMalformed" );
    SW_EXPECT_LOG( "RecastTileCache.NavTileBytesNot" );
    // 다시 베이크 타일은 `dtMeshHeader` 의 표(첫 4 바이트)를, 층 묶음은 첫 층의 표(묶음 머리 표 · 판 · 층 수 · 층 크기 뒤 16 바이트째)를 깬다.
    const NavObstacleMode arrMode[2]        = { NavObstacleMode::RebakeTiles, NavObstacleMode::TileCache };
    const size_t          arrMagicOffset[2] = { 0, Util::kFirstLayerOffset };
    for ( size_t caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        Util::BakedFloor floor{ arrMode[caseIndex] };
        SW_REQUIRE_TRUE( floor._polygonCount > 0u );
        NavTileData      broken      = floor._tile;
        const size_t     magicOffset = arrMagicOffset[caseIndex];
        SW_REQUIRE_TRUE( broken._bytes.size() > magicOffset );
        broken._bytes[magicOffset] = static_cast<uint8>( broken._bytes[magicOffset] ^ 0xFFu );
        SW_EXPECT_FALSE( floor._pNavMesh->replaceTile( broken ) );
        SW_EXPECT_EQUAL( floor._polygonCount, floor._pNavMesh->getPolygonCount() );
    }
}

/**
 * @brief [RecastNavMeshTest] 검사를 지난 바이트를 Detour 가 못 끼우면 뺀 옛 타일을 되돌린다. 되돌리기도 지면 그 자리가 비고 폴리곤 참조 번호가 오른다
 */
SW_TEST_CASE( RecastNavMeshTest, FailedTileAddPutsBackTheOldTile )
{
    SW_EXPECT_LOG( "RecastNavMesh.NavmeshRejectedTileBytes" );
    SW_EXPECT_LOG( "RecastNavMesh.OldTileNotRestored" );
    Util::BakedFloor floor{ NavObstacleMode::RebakeTiles };
    SW_REQUIRE_TRUE( floor._polygonCount > 0u );
    const uint32 revision = floor._pNavMesh->getRevision();

    RecastNavMeshTestAccess::failTileAdds( *floor._pNavMesh, 1 ); // 새 타일만 진다
    SW_EXPECT_FALSE( floor._pNavMesh->replaceTile( floor._tile ) );
    SW_EXPECT_EQUAL( floor._polygonCount, floor._pNavMesh->getPolygonCount() );
    SW_EXPECT_EQUAL( revision, floor._pNavMesh->getRevision() ); // 같은 참조로 돌아왔다

    RecastNavMeshTestAccess::failTileAdds( *floor._pNavMesh, 2 ); // 되돌리기도 진다
    SW_EXPECT_FALSE( floor._pNavMesh->replaceTile( floor._tile ) );
    SW_EXPECT_TRUE( floor._pNavMesh->getPolygonCount() < floor._polygonCount );
    SW_EXPECT_TRUE( floor._pNavMesh->getRevision() > revision );
}

/**
 * @brief [RecastNavMeshTest] 결함: Detour `addTile` 은 타일 머리의 표 · 판만 보고 개수 칸으로 주소를 잡고, 질의는 폴리곤의 꼭짓점 번호를 검사 없이 따라간다.
 *        쿠킹본(`.navmesh`)은 모드 팩이 실을 수 있어 꾸민 타일이 버퍼 밖을 읽게 했다 — 타일 바이트는 끼우기 전에 구역 크기와 번호 범위를 지나야 한다
 * @details 표 · 판은 그대로 두고 안쪽 칸만 깬다. 변이: `isWellFormedTile` 을 부르지 않으면 Detour 가 이 바이트를 모두 받아(반환 true) 다음 질의가 타일 밖을 읽는다.
 *          구운 그대로의 타일은 그대로 끼워진다(검사가 제 굽기의 결과를 거절하지 않는다).
 */
SW_TEST_CASE( RecastNavMeshTest, TileWithOutOfRangeIndexIsRefusedBeforeDetour )
{
    SW_EXPECT_LOG( "RecastNavMesh.TileBytesMalformed" );
    Util::BakedFloor floor{ NavObstacleMode::RebakeTiles };
    SW_REQUIRE_TRUE( floor._polygonCount > 0u );
    SW_EXPECT_TRUE( floor._pNavMesh->replaceTile( floor._tile ) ); // 대조: 구운 그대로
    SW_EXPECT_EQUAL( floor._polygonCount, floor._pNavMesh->getPolygonCount() );

    const int32  vertexCount = Util::readInt32( floor._tile._bytes, Util::kTileVertexCountOffset );
    const int32  polyCount   = Util::readInt32( floor._tile._bytes, Util::kTilePolyCountOffset );
    const size_t polyOffset  = Util::kTileHeaderBytes + static_cast<size_t>( vertexCount ) * sizeof( float32 ) * 3;
    SW_REQUIRE_TRUE( vertexCount > 0 && polyCount > 0 );
    SW_REQUIRE_TRUE( floor._tile._bytes.size() > polyOffset + Util::kPolyFirstVertexOffset + 1 );

    const auto expectRefused = [&floor]( const NavTileData& broken )
    {
        SW_EXPECT_FALSE( floor._pNavMesh->replaceTile( broken ) );
        SW_EXPECT_EQUAL( floor._polygonCount, floor._pNavMesh->getPolygonCount() ); // 옛 타일이 그대로다
    };
    NavTileData extraPolygon = floor._tile; // 개수 칸이 바이트 수와 맞지 않는다 — 폴리곤 구역이 뒤 구역을 덮는다
    Util::writeInt32( extraPolygon._bytes, Util::kTilePolyCountOffset, polyCount + 1 );
    expectRefused( extraPolygon );
    NavTileData hugeVertexCount = floor._tile; // 구역 크기의 합이 int 를 넘친다
    Util::writeInt32( hugeVertexCount._bytes, Util::kTileVertexCountOffset, 0x7fffffff );
    expectRefused( hugeVertexCount );
    NavTileData wildVertex = floor._tile; // 첫 폴리곤의 첫 꼭짓점 번호가 꼭짓점 수 밖이다 — 크기는 그대로라 Detour 는 받는다
    wildVertex._bytes[polyOffset + Util::kPolyFirstVertexOffset]     = 0xFF;
    wildVertex._bytes[polyOffset + Util::kPolyFirstVertexOffset + 1] = 0xFF;
    expectRefused( wildVertex );
    NavTileData otherPlace = floor._tile; // 머리의 자리가 끼우는 자리와 다르다 — Detour 는 머리의 자리에 끼운다
    Util::writeInt32( otherPlace._bytes, Util::kTileXOffset, floor._tile._tileX + 1 );
    expectRefused( otherPlace );
    NavTileData truncated = floor._tile;
    truncated._bytes.resize( Util::kTileHeaderBytes - 1 ); // 머리보다 짧다 — Detour 는 길이를 보지 않고 머리를 읽는다
    expectRefused( truncated );
}

/**
 * @brief [RecastNavMeshTest] 결함: 장애물 캐시의 층은 머리의 표 · 판만 보고 끼워졌고, 풀 때 길이를 믿고 베끼며 윤곽 걷기는 칸의 연결 비트를 믿고 격자 밖으로 나갔다
 *        — 층 바이트도 끼우기 전에 길이 · 자리 · 연결 비트를 지나야 한다
 * @details 변이: `isWellFormedLayer` 를 부르지 않으면 가장자리 연결 비트를 세운 층을 캐시가 받아(반환 true) 다시 지을 때 격자 밖 칸을 읽는다.
 */
SW_TEST_CASE( RecastNavMeshTest, CacheLayerWithOutwardConnectionIsRefusedBeforeDetour )
{
    SW_EXPECT_LOG( "RecastTileCache.NavTileBytesNot" );
    Util::BakedFloor floor{ NavObstacleMode::TileCache };
    SW_REQUIRE_TRUE( floor._polygonCount > 0u );
    SW_EXPECT_TRUE( floor._pNavMesh->replaceTile( floor._tile ) ); // 대조: 구운 그대로
    SW_EXPECT_EQUAL( floor._polygonCount, floor._pNavMesh->getPolygonCount() );

    const size_t widthOffset = Util::kFirstLayerOffset + Util::kLayerWidthOffset;
    SW_REQUIRE_TRUE( floor._tile._bytes.size() > widthOffset + 1 );
    const size_t cellCount        = static_cast<size_t>( floor._tile._bytes[widthOffset] ) * floor._tile._bytes[widthOffset + 1];
    const size_t connectionOffset = Util::kFirstLayerOffset + Util::kLayerHeaderBytes + cellCount * 2; // 높이 · 영역 뒤가 연결이다
    SW_REQUIRE_TRUE( cellCount > 0 && floor._tile._bytes.size() > connectionOffset );

    const auto expectRefused = [&floor]( const NavTileData& broken )
    {
        SW_EXPECT_FALSE( floor._pNavMesh->replaceTile( broken ) );
        SW_EXPECT_EQUAL( floor._polygonCount, floor._pNavMesh->getPolygonCount() );
    };
    NavTileData outward = floor._tile; // 칸 (0, 0) 이 -x 이웃과 이어졌다고 적는다 — 격자 밖이다
    outward._bytes[connectionOffset] = static_cast<uint8>( outward._bytes[connectionOffset] | 0x1u );
    expectRefused( outward );
    NavTileData wider = floor._tile; // 폭 칸만 키운다 — 격자 길이가 머리와 맞지 않는다
    wider._bytes[widthOffset] = static_cast<uint8>( wider._bytes[widthOffset] + 1u );
    expectRefused( wider );
    NavTileData otherPlace = floor._tile; // 층 머리의 타일 자리가 묶음의 자리와 다르다 — 메시 처리기가 그 자리로 묶음 표를 읽는다
    Util::writeInt32( otherPlace._bytes, Util::kFirstLayerOffset + Util::kLayerTileXOffset, floor._tile._tileX + 1000 );
    expectRefused( otherPlace );
}

SW_TEST_FILE_END()
