#include "pch.h"

#include "Engine/World/Navigation/Recast/RecastNavMesh.h"

#include "Core/Graph/UnionFind.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/World/Navigation/NavClusterGraph.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/Recast/DetourNavCrowd.h"
#include "Engine/World/Navigation/Recast/RecastTileCache.h"
#include "Engine/World/Navigation/Recast/RecastUtil.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"

#include <recastnavigation/DetourAlloc.h>
#include <recastnavigation/DetourNavMesh.h>
#include <recastnavigation/DetourNavMeshBuilder.h>
#include <recastnavigation/DetourNavMeshQuery.h>
#include <recastnavigation/Recast.h>
#include <recastnavigation/RecastAlloc.h>

namespace sw
{
    /** @brief 질의 객체를 빌리고 범위 끝에서 돌려줍니다(`acquireQuery` · `releaseQuery` 짝 — 조기 반환마다 손으로 풀지 않는다). 객체가 없으면 `get` 이 nullptr 입니다. */
    class RecastNavMesh::ScopedQuery
    {
    public:
        explicit ScopedQuery( const RecastNavMesh& navMesh )
            : _navMesh{ navMesh }
            , _bLocked{ SW_FALSE }
            , _pQuery{ navMesh.acquireQuery( _bLocked ) }
        {
        }
        ~ScopedQuery() { _navMesh.releaseQuery( _bLocked ); }

        ScopedQuery( const ScopedQuery& )            = delete;
        ScopedQuery& operator=( const ScopedQuery& ) = delete;

        dtNavMeshQuery* get() const { return _pQuery; }

    private:
        const RecastNavMesh& _navMesh;
        uint8                _bLocked;
        dtNavMeshQuery*      _pQuery;
    };

    namespace
    {
        struct RecastNavMeshInternal
        {
            static constexpr float32 kMinDetailSampleDistance = 0.9f; ///< Recast 는 이보다 촘촘한 세부 표본을 끈다
            static constexpr float32 kInnerEdgeAlpha          = 0.35f;

            /** @brief 질의 객체 하나의 노드 수(경로 찾기가 한 번에 펼치는 폴리곤 상한)입니다. */
            static constexpr int32 kMaxQueryNodeCount = 4096;
            /** @brief 경로가 지나는 폴리곤의 상한입니다. */
            static constexpr int32 kMaxPathPolyCount = 512;
            /**
             * @brief 내비메시 하나가 담는 타일 자리의 상한입니다. 64 비트 참조(`DT_POLYREF64`)의 타일 비트(28)가 정한다 — 32 비트 참조는 2^14 였다(감사 S-6).
             * @details 모든 비트가 1 인 번호는 남긴다(군중의 "모르는 링크" 표시). 타일당 폴리곤 비트(20)는 Recast 타일의 꼭짓점 상한(0xffff)보다 넉넉하다.
             */
            static constexpr uint64 kMaxTileSlotCount = ( uint64{ 1 } << DT_TILE_BITS ) - 1u;
            /** @brief 폴리 참조의 비트 수(64)입니다. 쿠킹본 백엔드 판의 아래 자리입니다(`getBackendFormatVersion`). */
            static constexpr uint32 kPolyRefBitCount = static_cast<uint32>( sizeof( dtPolyRef ) * 8u );
            /** @brief 쿠킹본 백엔드 판에서 Detour 판을 올려 놓는 자리 값입니다(판 = Detour 판 × 이 값 + 참조 비트 수). */
            static constexpr uint32 kBackendVersionDetourScale = 1000;

            static void* allocate( size_t size, rcAllocHint /*hint*/ )
            {
                return Memory::allocate( size, MemoryTag::Navigation );
            }

            static void* allocateDetour( size_t size, dtAllocHint /*hint*/ )
            {
                return Memory::allocate( size, MemoryTag::Navigation );
            }

            static void free( void* pPointer )
            {
                if ( pPointer != nullptr )
                    Memory::free( pPointer );
            }

            /** @brief @p navMesh 에 든 타일(헤더가 있는 칸)마다 @p function( const dtMeshTile& ) 을 부릅니다. */
            template <typename TFunction>
            static void forEachLoadedTile( const dtNavMesh& navMesh, TFunction&& function )
            {
                for ( int32 tileIndex = 0; tileIndex < navMesh.getMaxTiles(); ++tileIndex )
                {
                    const dtMeshTile* pTile = navMesh.getTile( tileIndex );
                    if ( pTile != nullptr && pTile->header != nullptr )
                        function( *pTile );
                }
            }

            /** @brief @p pNavMesh 를 보는 질의 객체를 만듭니다. 할당 · 초기화가 지면 nullptr 입니다(다음 질의가 다시 만든다). */
            static dtNavMeshQuery* createQuery( const dtNavMesh* pNavMesh )
            {
                dtNavMeshQuery* pQuery = dtAllocNavMeshQuery();
                if ( pQuery != nullptr && dtStatusFailed( pQuery->init( pNavMesh, kMaxQueryNodeCount ) ) )
                {
                    dtFreeNavMeshQuery( pQuery );
                    return nullptr;
                }
                return pQuery;
            }

            /** @brief Recast 와 Detour 의 할당을 엔진 할당기(태그 Navigation)로 돌립니다. 처음 만들 때 한 번 호출합니다. */
            static void installAllocators()
            {
                [[maybe_unused]] static const bool s_bRouted = []
                {
                    rcAllocSetCustom( &RecastNavMeshInternal::allocate, &RecastNavMeshInternal::free );
                    dtAllocSetCustom( &RecastNavMeshInternal::allocateDetour, &RecastNavMeshInternal::free );
                    return true;
                }();
            }

            /** @brief 링크 그림의 활 높이(두 끝 거리에 대한 비율)와 마디 수입니다. */
            static constexpr float32 kLinkArcHeightRatio   = 0.25f;
            static constexpr int32   kBakeBorderExtraCells = 3;       ///< 베이크 테두리 = 몸 반지름(셀 올림) + 이 셀 수
            static constexpr float32 kUnboundedHeight      = 1.0e30f; ///< 타일 베이크 영역의 높이 끝(XZ 만 본다)

            /** @brief 몸 반지름을 셀 수로 올림한 값입니다. */
            static int32 computeRadiusCells( const NavAgentTypeDef& agentType ) { return MathUtil::roundToIntClamped<int32>( MathUtil::ceil( agentType._radius / agentType._cellSize ) ); }
            /** @brief 베이크 테두리(셀)입니다. 이웃 타일의 기하가 이 타일 가장자리의 깎기를 바꾸는 너비다. */
            static int32 computeBakeBorderCells( const NavAgentTypeDef& agentType ) { return computeRadiusCells( agentType ) + kBakeBorderExtraCells; }
            /** @brief 베이크 테두리(미터)입니다. */
            static float32          computeBakeBorder( const NavAgentTypeDef& agentType ) { return static_cast<float32>( computeBakeBorderCells( agentType ) ) * agentType._cellSize; }
            static constexpr uint32 kLinkArcSegmentCount = 8;

            // ------------------------------------------------------------------------------
            // 타일 바이트 검사 — `RecastNavMesh::replaceTile` 이 Detour 에 넘기기 전에 부른다.
            // ------------------------------------------------------------------------------

            /** @brief 폴리곤 · 꼭짓점 번호 칸(unsigned short)이 가리킬 수 있는 개수의 상한입니다. */
            static constexpr int32 kMaxTileIndexedCount = 0xffff;
            /** @brief 땅 폴리곤의 가장 적은 꼭짓점 수와 링크 폴리곤의 꼭짓점 수(두 끝점)입니다. */
            static constexpr int32 kMinGroundPolyVertexCount = 3;
            static constexpr int32 kLinkPolyVertexCount      = 2;
            /** @brief 디테일 삼각형 하나의 바이트 수(꼭짓점 번호 셋 + 변 표시)와 "테두리 변이 하나라도 있다" 는 표시 비트입니다(`dtDetailTriEdgeFlags`). */
            static constexpr size_t kDetailTriangleBytes = 4;
            static constexpr uint8  kAnyBoundaryEdge     = ( DT_DETAIL_EDGE_BOUNDARY << 0 ) | ( DT_DETAIL_EDGE_BOUNDARY << 2 ) | ( DT_DETAIL_EDGE_BOUNDARY << 4 );

            /** @brief @p reader 에서 좌표 @p count 개를 읽어 넘깁니다. 모자라거나 좌표가 아닌 값(`RecastUtil::isCoordinate`)이 있으면 false 입니다. */
            [[nodiscard]] static bool readCoordinateList( ByteReader& reader, uint64 count )
            {
                if ( reader.validateElementCount( count, sizeof( float32 ) ) == false )
                    return false;
                for ( uint64 index = 0; index < count; ++index )
                {
                    if ( RecastUtil::isCoordinate( reader.readFloat32() ) == false )
                        return false;
                }
                return reader.hasFailed() == false; // 유한하지 않은 값은 읽개가 실패로 남긴다
            }

            /**
             * @brief 타일 바이트 @p tile 이 Detour 가 주소 계산에 쓰는 칸까지 맞는 타일이면 true 입니다.
             * @details `dtNavMesh::addTile` 은 머리의 표 · 판만 보고 개수 칸으로 구역 주소를 잡으며, 질의는 폴리곤 · 디테일 · BV 의 번호를 검사 없이 따라간다(Detour 1.6.0
             *          `DetourNavMesh.cpp` 의 `addTile` · `baseOffMeshLinks` · `closestPointOnDetailEdges` · `queryPolygonsInTile`). 쿠킹본(`.navmesh`)은 모드 팩이 실을 수 있는
             *          바깥 파일이라 타일 바이트를 믿지 않는다. 보는 것: 구역 크기의 합 = 바이트 수(`dtCreateNavMeshData` 의 차례), 자리(x · z · 층 0), 폴리곤의 종류 차례(땅 → 링크) ·
             *          꼭짓점 · 이웃 번호, 디테일의 구간 · 번호 · 테두리 변, BV 의 잎 · 건너뛰기, 링크의 폴리곤 번호, 좌표의 크기.
             *          링크 구역(`dtLink`)은 `addTile` 이 통째로 다시 쓰므로 내용을 보지 않는다.
             */
            [[nodiscard]] static bool isWellFormedTile( const NavTileData& tile )
            {
                static_assert( sizeof( dtMeshHeader ) % 4 == 0 && sizeof( dtPoly ) % 4 == 0 && sizeof( dtLink ) % 4 == 0 && sizeof( dtPolyDetail ) % 4 == 0 && sizeof( dtBVNode ) % 4 == 0 &&
                                   sizeof( dtOffMeshConnection ) % 4 == 0,
                               "Detour 는 구역마다 4 바이트로 맞춘다(dtAlign4) - 원소 크기가 4 의 배수라야 구역 크기가 개수 x 원소 크기다" );
                if ( tile._bytes.size() > static_cast<size_t>( MathUtil::kMaxInt32 ) )
                    return false; // `addTile` 의 크기 인자가 int 다
                ByteReader         reader{ tile._bytes.data(), tile._bytes.size() };
                const dtMeshHeader header = reader.readPod<dtMeshHeader>();
                if ( reader.hasFailed() )
                    return false;
                const bool bFormat = header.magic == DT_NAVMESH_MAGIC && header.version == DT_NAVMESH_VERSION;
                const bool bPlace  = header.x == tile._tileX && header.y == tile._tileZ && header.layer == 0;
                if ( bFormat == false || bPlace == false )
                    return false;
                for ( const float32 value : { header.walkableHeight, header.walkableRadius, header.walkableClimb, header.bvQuantFactor, header.bmin[0], header.bmin[1], header.bmin[2], header.bmax[0],
                                              header.bmax[1], header.bmax[2] } )
                {
                    if ( RecastUtil::isCoordinate( value ) == false )
                        return false;
                }
                for ( const int32 count : { header.polyCount, header.vertCount, header.maxLinkCount, header.detailMeshCount, header.detailVertCount, header.detailTriCount, header.bvNodeCount,
                                            header.offMeshConCount, header.offMeshBase } )
                {
                    if ( count < 0 )
                        return false;
                }
                // 땅 폴리곤이 앞이고 링크 폴리곤이 `offMeshBase` 부터다. 디테일은 땅 폴리곤마다 하나다. 링크 구역은 `addTile` 이 끝 칸부터 쓰므로 하나는 있어야 한다.
                const int32 groundCount = header.offMeshBase;
                const bool  bInRange    = header.polyCount <= kMaxTileIndexedCount && header.vertCount <= kMaxTileIndexedCount && header.maxLinkCount >= 1;
                const bool  bSplit      = groundCount <= header.polyCount && header.polyCount - groundCount == header.offMeshConCount && header.detailMeshCount == groundCount;
                if ( bInRange == false || bSplit == false )
                    return false;

                // 구역은 머리 뒤에 이 차례로 빈틈없이 놓인다. 개수는 읽개가 남은 바이트로 먼저 거른다.
                vector<dtPoly>              listPoly;
                vector<dtPolyDetail>        listDetail;
                vector<dtBVNode>            listNode;
                vector<dtOffMeshConnection> listLink;
                const uint64                vertexFloatCount = static_cast<uint64>( header.vertCount ) * 3u;
                const uint64                detailFloatCount = static_cast<uint64>( header.detailVertCount ) * 3u;
                const uint64                linkCount        = static_cast<uint64>( header.maxLinkCount );
                const uint64                triangleCount    = static_cast<uint64>( header.detailTriCount );
                if ( readCoordinateList( reader, vertexFloatCount ) == false || reader.readPodList( listPoly, static_cast<uint64>( header.polyCount ) ) == false )
                    return false;
                if ( reader.validateElementCount( linkCount, sizeof( dtLink ) ) == false || reader.skipBytes( static_cast<size_t>( linkCount ) * sizeof( dtLink ) ) == false )
                    return false;
                if ( reader.readPodList( listDetail, static_cast<uint64>( header.detailMeshCount ) ) == false || readCoordinateList( reader, detailFloatCount ) == false )
                    return false;
                if ( reader.validateElementCount( triangleCount, kDetailTriangleBytes ) == false )
                    return false;
                const uint8* const pDetailTriangle = reader.readView( static_cast<size_t>( triangleCount ) * kDetailTriangleBytes );
                const bool         bTablesRead     = reader.readPodList( listNode, static_cast<uint64>( header.bvNodeCount ) ) && reader.readPodList( listLink, static_cast<uint64>( header.offMeshConCount ) );
                if ( bTablesRead == false || reader.isFullyRead() == false )
                    return false;

                for ( int32 polyIndex = 0; polyIndex < header.polyCount; ++polyIndex )
                {
                    const dtPoly& poly        = listPoly[static_cast<size_t>( polyIndex )];
                    const bool    bGround     = polyIndex < groundCount;
                    const int32   minVertex   = bGround ? kMinGroundPolyVertexCount : kLinkPolyVertexCount;
                    const int32   maxVertex   = bGround ? DT_VERTS_PER_POLYGON : kLinkPolyVertexCount;
                    const bool    bType       = poly.getType() == ( bGround ? DT_POLYTYPE_GROUND : DT_POLYTYPE_OFFMESH_CONNECTION );
                    const bool    bVertexSpan = minVertex <= poly.vertCount && poly.vertCount <= maxVertex;
                    if ( bType == false || bVertexSpan == false )
                        return false;
                    for ( int32 corner = 0; corner < poly.vertCount; ++corner )
                    {
                        // 이웃 칸은 0(벽) · 타일 밖 표시(`DT_EXT_LINK`) · 땅 폴리곤 번호 + 1 이다.
                        const uint16 neighbour  = poly.neis[corner];
                        const bool   bNeighbour = neighbour == 0 || ( neighbour & DT_EXT_LINK ) != 0 || neighbour <= groundCount;
                        if ( poly.verts[corner] >= header.vertCount || bNeighbour == false )
                            return false;
                    }
                }
                for ( int32 polyIndex = 0; polyIndex < groundCount; ++polyIndex )
                {
                    const dtPoly&       poly    = listPoly[static_cast<size_t>( polyIndex )];
                    const dtPolyDetail& detail  = listDetail[static_cast<size_t>( polyIndex )];
                    const bool          bRanges = ByteReader::isRangeInside( detail.vertBase, detail.vertCount, static_cast<uint64>( header.detailVertCount ) ) &&
                                                  ByteReader::isRangeInside( detail.triBase, detail.triCount, triangleCount );
                    if ( bRanges == false )
                        return false;
                    // 삼각형의 꼭짓점 번호는 폴리곤 꼭짓점 다음에 디테일 꼭짓점을 잇는다. 폴리곤 밖의 점을 붙일 때 Detour 는 테두리 변이 하나는 있다고 보고 그 끝점을 바로 읽는다.
                    const uint32 cornerCount   = static_cast<uint32>( poly.vertCount ) + detail.vertCount;
                    bool         bBoundaryEdge = false;
                    for ( uint32 triangle = 0; triangle < detail.triCount; ++triangle )
                    {
                        const uint8* const pTriangle = pDetailTriangle + ( static_cast<size_t>( detail.triBase ) + triangle ) * kDetailTriangleBytes;
                        const bool         bCorners  = pTriangle[0] < cornerCount && pTriangle[1] < cornerCount && pTriangle[2] < cornerCount;
                        if ( bCorners == false )
                            return false;
                        bBoundaryEdge = bBoundaryEdge || ( pTriangle[3] & kAnyBoundaryEdge ) != 0;
                    }
                    if ( bBoundaryEdge == false )
                        return false;
                }
                for ( int32 nodeIndex = 0; nodeIndex < header.bvNodeCount; ++nodeIndex )
                {
                    // 잎(0 이상)은 땅 폴리곤 번호, 가지(음수)는 건너뛸 마디 수의 음수다 — 건너뛰기는 앞으로만, 끝을 넘지 않게 간다.
                    const int64 value   = listNode[static_cast<size_t>( nodeIndex )].i;
                    const bool  bLeaf   = 0 <= value && value < groundCount;
                    const bool  bBranch = value < 0 && nodeIndex - value <= header.bvNodeCount;
                    if ( bLeaf == false && bBranch == false )
                        return false;
                }
                for ( int32 linkIndex = 0; linkIndex < header.offMeshConCount; ++linkIndex )
                {
                    // 링크 i 의 폴리곤은 `offMeshBase + i` 다. Detour 는 이 번호로 폴리곤과 그 두 끝점을 바로 읽고 쓴다.
                    const dtOffMeshConnection& link = listLink[static_cast<size_t>( linkIndex )];
                    if ( link.poly != groundCount + linkIndex || RecastUtil::isCoordinate( link.rad ) == false )
                        return false;
                    for ( const float32 value : link.pos )
                    {
                        if ( RecastUtil::isCoordinate( value ) == false )
                            return false;
                    }
                }
                return true;
            }

            /** @brief 시작 · 끝 · 레이캐스트가 모두 이 함수로 붙으므로 상자 밖 점에 붙는 길이 없다(규칙은 `RecastUtil::findPolyInBox`). */
            static dtPolyRef findPolyInBox( const dtNavMeshQuery* pQuery, const float3& position, const float3& searchExtent, const dtQueryFilter& filter, float32* pOutNearest )
            {
                return RecastUtil::findPolyInBox( pQuery, position.data(), searchExtent.data(), &filter, pOutNearest );
            }

            // ------------------------------------------------------------------------------
            // 타일 베이크 단계 — `RecastNavMesh::bakeTile` 이 위에서 아래로 부른다.
            // ------------------------------------------------------------------------------

            /** @brief 에이전트 설정과 타일 범위(베이크 테두리 포함)로 Recast 구성을 만듭니다. */
            static rcConfig makeConfig( const NavAgentTypeDef& agent, const AABB& tileBounds, float32 minY, float32 maxY )
            {
                rcConfig config{};
                config.cs                     = agent._cellSize;
                config.ch                     = agent._cellHeight;
                config.walkableSlopeAngle     = agent._maxSlope.degrees();
                config.walkableHeight         = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( agent._height / config.ch ) );
                config.walkableClimb          = GridTopology::floorToCoordinate( agent._maxClimb / config.ch );
                config.walkableRadius         = computeRadiusCells( agent );
                config.maxEdgeLen             = static_cast<int32>( agent._maxEdgeLength / config.cs );
                config.maxSimplificationError = agent._maxEdgeError;
                config.minRegionArea          = static_cast<int32>( agent._minRegionSize * agent._minRegionSize );
                config.mergeRegionArea        = static_cast<int32>( agent._mergeRegionSize * agent._mergeRegionSize );
                config.maxVertsPerPoly        = DT_VERTS_PER_POLYGON;
                config.tileSize               = static_cast<int32>( agent._tileSize );
                config.borderSize             = computeBakeBorderCells( agent );
                config.width                  = config.tileSize + config.borderSize * 2;
                config.height                 = config.tileSize + config.borderSize * 2;
                config.detailSampleDist       = agent._detailSampleDistance < kMinDetailSampleDistance ? 0.0f : config.cs * agent._detailSampleDistance;
                config.detailSampleMaxError   = config.ch * agent._detailSampleMaxError;

                const float32 border = static_cast<float32>( config.borderSize ) * config.cs;
                config.bmin[0]       = tileBounds._min._x - border;
                config.bmin[1]       = minY;
                config.bmin[2]       = tileBounds._min._z - border;
                config.bmax[0]       = tileBounds._max._x + border;
                config.bmax[1]       = maxY;
                config.bmax[2]       = tileBounds._max._z + border;
                return config;
            }

            /** @brief 시작점이 이 타일에 포함된 오프 메시 링크만 모읍니다(Detour 는 바깥에서 시작하는 링크를 버린다). 끝은 이웃 타일이 끼워질 때 연결된다. */
            static vector<NavOffMeshLink> collectLinksInTile( const NavMeshGeometry& geometry, const AABB& tileBounds )
            {
                vector<NavOffMeshLink> listLinkInTile;
                for ( const NavOffMeshLink& link : geometry.getOffMeshLinks() )
                {
                    const bool bStartInTile = tileBounds._min._x <= link._start._x && link._start._x < tileBounds._max._x && tileBounds._min._z <= link._start._z &&
                                              link._start._z < tileBounds._max._z;
                    if ( bStartInTile == false )
                        continue;
                    // Detour 는 링크의 끝을 이 타일과 여덟 이웃에서만 찾는다(`connectExtOffMeshLinks`) — 더 먼 끝은 조용히 이어지지 않는다. 스트리밍 월드의 다리 · 문도 같은 규칙이다.
                    const float32 tileSize    = tileBounds._max._x - tileBounds._min._x;
                    const bool    bEndInReach = tileBounds._min._x - tileSize <= link._end._x && link._end._x < tileBounds._max._x + tileSize && tileBounds._min._z - tileSize <= link._end._z &&
                                                link._end._z < tileBounds._max._z + tileSize;
                    if ( bEndInReach == false )
                    {
                        SW_LOG_ERROR_ID( "RecastNavMesh.OffMeshLinkSpansTiles", "Off-mesh link %# from (%#, %#) to (%#, %#) reaches past the neighbouring navmesh tile (%# m) - Detour cannot join it; split it or raise the tile size",
                                         link._userID, link._start._x, link._start._z, link._end._x, link._end._z, tileSize );
                        continue;
                    }
                    listLinkInTile.push_back( link );
                }
                return listLinkInTile;
            }

            /**
             * @brief 삼각형들을 차례로 @p outField 에 복셀화합니다. 결과는 `rcRasterizeTriangles` 와 비트까지 같습니다. 메모리가 모자라면 false 입니다.
             * @details 촘촘한 렌더 메시는 삼각형 대부분이 높이장 한 칸(0.2 m)보다 작은데 Recast 는 그런 삼각형도 행 · 열마다 다각형 자르기를 돈다.
             *          한 칸 안에 든 삼각형은 잘라도 세 꼭짓점 그대로이므로 높이 범위로 바로 스팬을 넣고, 나머지는 `rcRasterizeTriangle` 에 넘긴다.
             *          칸 번호 · 자르는 면 · 스팬 높이의 식은 `rasterizeTri`(Recast 1.6.0 `RecastRasterization.cpp`)의 것을 그대로 쓴다. Recast 판을 올리면 함께 맞춘다.
             *          shortcut: 한 타일의 삼각형은 한 워커가 차례로 넣는다, 이 단계가 다시 타일 베이크의 대부분이 되면 행 띠마다 나눈다.
             */
            [[nodiscard]] static bool rasterizeTriangles( rcContext& context, const float3* pVertex, const int32* pTriangleIndex, const uint8* pArea, const int32 triangleCount, const int32 walkableClimb,
                                                          rcHeightfield& outField )
            {
                const float32 inverseCellSize   = 1.0f / outField.cs;
                const float32 inverseCellHeight = 1.0f / outField.ch;
                const float3  fieldMin{ outField.bmin[0], outField.bmin[1], outField.bmin[2] };
                for ( int32 triangleIndex = 0; triangleIndex < triangleCount; ++triangleIndex )
                {
                    const int32* const pCorner  = pTriangleIndex + static_cast<size_t>( triangleIndex ) * 3;
                    const float3&      a        = pVertex[pCorner[0]];
                    const float3&      b        = pVertex[pCorner[1]];
                    const float3&      c        = pVertex[pCorner[2]];
                    const float3       boxMin   = float3::min( a, float3::min( b, c ) );
                    const float3       boxMax   = float3::max( a, float3::max( b, c ) );
                    const bool         bAbove   = fieldMin._x <= boxMin._x && fieldMin._y <= boxMin._y && fieldMin._z <= boxMin._z;
                    const bool         bBelow   = boxMax._x <= outField.bmax[0] && boxMax._y <= outField.bmax[1] && boxMax._z <= outField.bmax[2];
                    bool               bOneCell = false;
                    int32              cellX    = 0;
                    int32              cellZ    = 0;
                    if ( bAbove && bBelow )
                    {
                        cellX             = static_cast<int32>( ( boxMin._x - fieldMin._x ) * inverseCellSize );
                        cellZ             = static_cast<int32>( ( boxMin._z - fieldMin._z ) * inverseCellSize );
                        const int32 lastX = static_cast<int32>( ( boxMax._x - fieldMin._x ) * inverseCellSize );
                        const int32 lastZ = static_cast<int32>( ( boxMax._z - fieldMin._z ) * inverseCellSize );
                        const bool  bSame = cellX == lastX && cellZ == lastZ && cellX < outField.width && cellZ < outField.height;
                        // 칸 번호(역수를 곱해 자름)와 자르는 면(칸 번호 × 칸 크기)은 반올림이 어긋날 수 있다. 면을 넘는 꼭짓점이 있으면 Recast 가 자른다.
                        const float32 planeX = ( fieldMin._x + static_cast<float32>( cellX ) * outField.cs ) + outField.cs;
                        const float32 planeZ = ( fieldMin._z + static_cast<float32>( cellZ ) * outField.cs ) + outField.cs;
                        bOneCell             = bSame && planeX - boxMax._x >= 0.0f && planeZ - boxMax._z >= 0.0f;
                    }
                    bool bAdded = false;
                    if ( bOneCell )
                    {
                        const int32 spanMin = MathUtil::clamp( static_cast<int32>( MathUtil::floor( ( boxMin._y - fieldMin._y ) * inverseCellHeight ) ), 0, RC_SPAN_MAX_HEIGHT );
                        const int32 spanMax = MathUtil::clamp( static_cast<int32>( MathUtil::ceil( ( boxMax._y - fieldMin._y ) * inverseCellHeight ) ), spanMin + 1, RC_SPAN_MAX_HEIGHT );
                        bAdded              = rcAddSpan( &context, outField, cellX, cellZ, static_cast<uint16>( spanMin ), static_cast<uint16>( spanMax ), pArea[triangleIndex], walkableClimb );
                    }
                    else
                    {
                        bAdded = rcRasterizeTriangle( &context, a.data(), b.data(), c.data(), pArea[triangleIndex], outField, walkableClimb );
                    }
                    if ( bAdded == false )
                        return false;
                }
                return true;
            }

            /** @brief 타일 베이크의 중간 결과를 들고 단계(복셀화 → 부피 칠하기 → 타일 바이트)를 차례로 돌립니다. 끝에서 해제합니다(실패로 빠져나가도 해제합니다). */
            class BuildScratch
            {
            public:
                BuildScratch()                                 = default;
                BuildScratch( const BuildScratch& )            = delete;
                BuildScratch& operator=( const BuildScratch& ) = delete;
                ~BuildScratch()
                {
                    rcFreeHeightField( _pSolid );
                    rcFreeCompactHeightfield( _pCompact );
                    rcFreeContourSet( _pContour );
                    rcFreePolyMesh( _pPolyMesh );
                    rcFreePolyMeshDetail( _pDetail );
                }

                /**
                 * @brief 타일에 닿는 삼각형을 복셀화하고 걸을 수 있는 영역을 깎아 압축 높이장(`getCompact`)을 만듭니다. 실패하면 false 입니다.
                 * @details 타일에 닿는 삼각형만 번호와 영역을 모아 한 번에 복셀화한다. 경사가 걸을 수 없는 삼각형은 영역을 지운다(막기는 한다).
                 */
                [[nodiscard]] bool buildCompactHeightfield( rcContext& context, const NavMeshGeometry& geometry, const vector<uint32>& listTriangle, const rcConfig& config )
                {
                    const vector<float3>& listVertex = geometry.getVertices();
                    const vector<uint32>& listIndex  = geometry.getIndices();
                    const vector<uint8>&  listArea   = geometry.getTriangleAreas();
                    static_assert( sizeof( float3 ) == sizeof( float32 ) * 3, "float3 must be three packed floats for Recast" );
                    const float32* pVertex     = reinterpret_cast<const float32*>( listVertex.data() );
                    const int32    vertexCount = static_cast<int32>( listVertex.size() );

                    _pSolid = rcAllocHeightfield();
                    if ( _pSolid == nullptr || rcCreateHeightfield( &context, *_pSolid, config.width, config.height, config.bmin, config.bmax, config.cs, config.ch ) == false )
                        return false;

                    vector<int32> listTriangleIndex( listTriangle.size() * 3 );
                    vector<uint8> triangleAreas( listTriangle.size() );
                    for ( size_t slot = 0; slot < listTriangle.size(); ++slot )
                    {
                        const uint32 triangleIndex      = listTriangle[slot];
                        listTriangleIndex[slot * 3 + 0] = static_cast<int32>( listIndex[triangleIndex * 3 + 0] );
                        listTriangleIndex[slot * 3 + 1] = static_cast<int32>( listIndex[triangleIndex * 3 + 1] );
                        listTriangleIndex[slot * 3 + 2] = static_cast<int32>( listIndex[triangleIndex * 3 + 2] );
                        triangleAreas[slot]             = RecastUtil::toRecastArea( listArea[triangleIndex] );
                    }
                    const int32 triangleCount = static_cast<int32>( listTriangle.size() );
                    rcClearUnwalkableTriangles( &context, config.walkableSlopeAngle, pVertex, vertexCount, listTriangleIndex.data(), triangleCount, triangleAreas.data() );
                    if ( rasterizeTriangles( context, listVertex.data(), listTriangleIndex.data(), triangleAreas.data(), triangleCount, config.walkableClimb, *_pSolid ) == false )
                        return false;

                    rcFilterLowHangingWalkableObstacles( &context, config.walkableClimb, *_pSolid );
                    rcFilterLedgeSpans( &context, config.walkableHeight, config.walkableClimb, *_pSolid );
                    rcFilterWalkableLowHeightSpans( &context, config.walkableHeight, *_pSolid );

                    _pCompact = rcAllocCompactHeightfield();
                    if ( _pCompact == nullptr || rcBuildCompactHeightfield( &context, config.walkableHeight, config.walkableClimb, *_pSolid, *_pCompact ) == false )
                        return false;
                    rcFreeHeightField( _pSolid );
                    _pSolid = nullptr;
                    return rcErodeWalkableArea( &context, config.walkableRadius, *_pCompact );
                }

                /** @brief 볼록 부피를 칠합니다. 깎은 뒤에 칠하므로, 뚫는 부피(장애물)는 몸 반지름만큼 넓혀서 칠한다(유니티 Carve 와 같은 결과다). */
                void markConvexVolumes( rcContext& context, const vector<NavConvexVolume>& listVolume, float32 agentRadius, const rcConfig& config )
                {
                    vector<float32> listVolumePoint;
                    vector<float32> listOffsetPoint;
                    for ( const NavConvexVolume& volume : listVolume )
                    {
                        if ( volume.isValid() == false )
                        {
                            // NaN 점은 경계 비교를 모두 지나 Recast 칠하기에 들어간다. 덧칠 부피는 장애물 컴포넌트 같은 바깥에서 오므로 여기서 거른다.
                            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshVolumeInvalid", "Navmesh volume has %# points or a non-finite point or height - the volume is left out", static_cast<uint32>( volume._listPoint.size() ) );
                            continue;
                        }
                        const AABB volumeBounds = volume.computeBounds();
                        const bool bOverlaps    = volumeBounds._min._x <= config.bmax[0] && config.bmin[0] <= volumeBounds._max._x && volumeBounds._min._z <= config.bmax[2] &&
                                                  config.bmin[2] <= volumeBounds._max._z;
                        if ( bOverlaps == false )
                            continue;
                        listVolumePoint.clear();
                        for ( const float3& point : volume._listPoint )
                        {
                            listVolumePoint.push_back( point._x );
                            listVolumePoint.push_back( volume._minY );
                            listVolumePoint.push_back( point._z );
                        }
                        const uint8    recastArea  = RecastUtil::toRecastArea( volume._area );
                        const int32    pointCount  = static_cast<int32>( volume._listPoint.size() );
                        const float32* pPolygon    = listVolumePoint.data();
                        int32          polygonSize = pointCount;
                        if ( recastArea == RC_NULL_AREA && agentRadius > 0.0f )
                        {
                            const int32 maxOffsetPoint = pointCount * 4 + 8;
                            listOffsetPoint.assign( static_cast<size_t>( maxOffsetPoint ) * 3, 0.0f );
                            const int32 offsetCount = rcOffsetPoly( listVolumePoint.data(), pointCount, agentRadius, listOffsetPoint.data(), maxOffsetPoint );
                            if ( offsetCount >= 3 )
                            {
                                pPolygon    = listOffsetPoint.data();
                                polygonSize = offsetCount;
                            }
                        }
                        rcMarkConvexPolyArea( &context, pPolygon, polygonSize, volume._minY, volume._maxY, recastArea, *_pCompact );
                    }
                }

                /**
                 * @brief 압축 높이장에서 영역 · 윤곽 · 폴리곤 메시 · 상세 메시를 짓고 Detour 타일 바이트(`outTile._bytes`)로 만듭니다.
                 * @return 짓다 실패하면 false 입니다. 윤곽이나 폴리곤이 없는 타일은 true 이며 바이트가 비어 있습니다.
                 */
                [[nodiscard]] bool buildTileData( rcContext& context, const NavMeshGeometry& geometry, const NavAgentTypeDef& agent, const rcConfig& config, const AABB& tileBounds, int32 tileX,
                                                  int32 tileZ, NavTileData& outTile )
                {
                    if ( rcBuildDistanceField( &context, *_pCompact ) == false ||
                         rcBuildRegions( &context, *_pCompact, config.borderSize, config.minRegionArea, config.mergeRegionArea ) == false )
                        return false;
                    _pContour = rcAllocContourSet();
                    if ( _pContour == nullptr || rcBuildContours( &context, *_pCompact, config.maxSimplificationError, config.maxEdgeLen, *_pContour ) == false )
                        return false;
                    if ( _pContour->nconts == 0 )
                        return true;
                    _pPolyMesh = rcAllocPolyMesh();
                    if ( _pPolyMesh == nullptr || rcBuildPolyMesh( &context, *_pContour, config.maxVertsPerPoly, *_pPolyMesh ) == false )
                        return false;
                    _pDetail = rcAllocPolyMeshDetail();
                    if ( _pDetail == nullptr ||
                         rcBuildPolyMeshDetail( &context, *_pPolyMesh, *_pCompact, config.detailSampleDist, config.detailSampleMaxError, *_pDetail ) == false )
                        return false;
                    rcPolyMesh& polyMesh = *_pPolyMesh;
                    if ( polyMesh.npolys == 0 )
                        return true;
                    if ( polyMesh.nverts >= 0xffff )
                    {
                        SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshTileVerticesRaise", "Navmesh '%#' tile (%#, %#) has %# vertices - raise the cell size or lower the tile size", agent._name.c_str(), tileX, tileZ, polyMesh.nverts );
                        return false;
                    }
                    // 영역 → 표시 비트(거름의 영역 비트와 같다).
                    RecastUtil::applyPolyFlags( polyMesh.areas, polyMesh.flags, polyMesh.npolys );
                    // 오프 메시 링크 — 시작점이 이 타일에 포함된 것만 싣는다.
                    RecastLinkArrays links;
                    links.assign( collectLinksInTile( geometry, tileBounds ) );

                    dtNavMeshCreateParams params{};
                    params.verts            = polyMesh.verts;
                    params.vertCount        = polyMesh.nverts;
                    params.polys            = polyMesh.polys;
                    params.polyAreas        = polyMesh.areas;
                    params.polyFlags        = polyMesh.flags;
                    params.polyCount        = polyMesh.npolys;
                    params.nvp              = polyMesh.nvp;
                    params.detailMeshes     = _pDetail->meshes;
                    params.detailVerts      = _pDetail->verts;
                    params.detailVertsCount = _pDetail->nverts;
                    params.detailTris       = _pDetail->tris;
                    params.detailTriCount   = _pDetail->ntris;
                    links.applyTo( params );
                    params.walkableHeight = agent._height;
                    params.walkableRadius = agent._radius;
                    params.walkableClimb  = agent._maxClimb;
                    params.tileX          = tileX;
                    params.tileY          = tileZ;
                    params.tileLayer      = 0;
                    rcVcopy( params.bmin, polyMesh.bmin );
                    rcVcopy( params.bmax, polyMesh.bmax );
                    params.cs          = config.cs;
                    params.ch          = config.ch;
                    params.buildBvTree = true;
                    uint8* pData       = nullptr;
                    int32  dataSize    = 0;
                    if ( dtCreateNavMeshData( &params, &pData, &dataSize ) == false )
                        return false;
                    outTile._bytes.assign( pData, pData + dataSize );
                    dtFree( pData );
                    return true;
                }

                /** @brief 깎고 칠한 압축 높이장입니다. `buildCompactHeightfield` 가 참을 돌려준 뒤에만 부른다. */
                rcCompactHeightfield& getCompact() { return *_pCompact; }

            private:
                rcHeightfield*        _pSolid{ nullptr };
                rcCompactHeightfield* _pCompact{ nullptr };
                rcContourSet*         _pContour{ nullptr };
                rcPolyMesh*           _pPolyMesh{ nullptr };
                rcPolyMeshDetail*     _pDetail{ nullptr };
            };
        };
    } // namespace

    RecastNavMesh::RecastNavMesh()
        : _agentType{}
        , _grid{}
        , _uniqueDisabledLinkID{}
        , _arrQuery{}
        , _querySlotCount{ 0 }
        , _pSharedQuery{ nullptr }
        , _sharedQueryMutex{}
        , _pNavMesh{ nullptr }
        , _pTileCache{}
        , _minY{ 0.0f }
        , _maxY{ 0.0f }
        , _revision{ 0 }
    {
        RecastNavMeshInternal::installAllocators();
    }

    RecastNavMesh::~RecastNavMesh()
    {
        shutdown();
    }

    bool RecastNavMesh::initialize( const NavAgentTypeDef& agentType, const NavMeshSettings& areaTable, const AABB& bounds )
    {
        using Internal = RecastNavMeshInternal;
        shutdown();
        // 코드로 만든 표는 `NavMeshSettings::validate` 를 지나지 않았을 수 있다. 상한 밖 영역은 `toRecastArea` 가 걷지 못함으로 바꿔 길이 조용히 사라진다.
        if ( areaTable._listArea.size() > NavigationConstant::kMaxAreaCount )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshTooManyAreas", "Navmesh '%#' gets %# areas - at most %# fit in the polygon flags", agentType._name.c_str(), static_cast<uint32>( areaTable._listArea.size() ),
                             static_cast<uint32>( NavigationConstant::kMaxAreaCount ) );
            return false;
        }
        _agentType                  = agentType;
        const bool    bFiniteBounds = MathUtil::isFinite( bounds._min._x ) && MathUtil::isFinite( bounds._min._y ) && MathUtil::isFinite( bounds._min._z ) &&
                                      MathUtil::isFinite( bounds._max._x ) && MathUtil::isFinite( bounds._max._y ) && MathUtil::isFinite( bounds._max._z );
        const float32 tileWorldSize = static_cast<float32>( agentType._tileSize ) * agentType._cellSize;
        const bool    bBoundsValid  = bFiniteBounds && bounds.isValid();
        if ( bBoundsValid == false || ( tileWorldSize > 0.0f ) == false )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshNeedsValidBounds", "Navmesh '%#' needs valid finite bounds and a positive tile size", agentType._name.c_str() );
            return false;
        }
        // 칸 수는 실수(float64)로 상한과 견준 뒤에야 정수로 바꾼다. 쿠킹본 머리의 경계 · 폭주한 입력이 int32 를 넘으면 변환이 UB 다.
        const float64 tileCountX = MathUtil::max( 1.0, MathUtil::ceil( ( static_cast<float64>( bounds._max._x ) - bounds._min._x ) / tileWorldSize ) );
        const float64 tileCountZ = MathUtil::max( 1.0, MathUtil::ceil( ( static_cast<float64>( bounds._max._z ) - bounds._min._z ) / tileWorldSize ) );
        if ( tileCountX * tileCountZ > static_cast<float64>( agentType._maxTileCount ) )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshTooManyTiles", "Navmesh '%#' bounds span %# x %# tiles - more than the agent type's _maxTileCount %#; raise the tile size or the limit", agentType._name.c_str(),
                             tileCountX, tileCountZ, agentType._maxTileCount );
            return false;
        }
        _grid._origin        = bounds._min;
        _grid._tileWorldSize = tileWorldSize;
        _grid._tileCountX    = static_cast<int32>( tileCountX );
        _grid._tileCountZ    = static_cast<int32>( tileCountZ );
        // 높이 범위는 몸 높이만큼 넉넉히 잡는다. 파괴로 생긴 조각이 원래 상자 위로 조금 솟아도 그 타일을 다시 베이크하게 하려는 것이다.
        _minY = bounds._min._y - agentType._height;
        _maxY = bounds._max._y + agentType._height;

        // 장애물 캐시는 타일 자리마다 높이 층 여럿을 내비메시 타일로 짓는다 — 자리 수가 층 상한만큼 곱해진다.
        const bool   bTileCache    = agentType._obstacleMode == NavObstacleMode::TileCache;
        const uint32 slotsPerTile  = bTileCache ? NavigationConstant::kMaxCacheLayerCount : 1u;
        const uint64 tileSlotCount = static_cast<uint64>( _grid._tileCountX ) * static_cast<uint64>( _grid._tileCountZ ) * slotsPerTile; // int32 곱은 큰 경계에서 넘친다
        if ( tileSlotCount > Internal::kMaxTileSlotCount )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshNeedsTilesMost", "Navmesh '%#' needs %# tile slots - at most %# fit in a 64-bit polygon reference; raise the tile size", agentType._name.c_str(),
                             tileSlotCount, Internal::kMaxTileSlotCount );
            _grid = NavTileGrid{};
            return false;
        }
        dtNavMeshParams params{};
        params.orig[0]    = _grid._origin._x;
        params.orig[1]    = _grid._origin._y;
        params.orig[2]    = _grid._origin._z;
        params.tileWidth  = tileWorldSize;
        params.tileHeight = tileWorldSize;
        params.maxTiles   = static_cast<int32>( tileSlotCount ); // 64 비트 참조는 비트를 나누지 않는다 — 자리 수만큼만 잡는다
        params.maxPolys   = static_cast<int32>( 1u << DT_POLY_BITS );
        _pNavMesh         = dtAllocNavMesh();
        if ( _pNavMesh == nullptr || dtStatusFailed( _pNavMesh->init( &params ) ) )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshCouldNotInitialized", "Navmesh '%#' could not be initialized", agentType._name.c_str() );
            shutdown();
            return false;
        }
        if ( bTileCache )
        {
            _pTileCache = make_unique<RecastTileCache>();
            if ( _pTileCache->initialize( agentType, _grid, _minY ) == false )
            {
                shutdown();
                return false;
            }
        }
        _querySlotCount = EngineThreadAccess::getParallelScratchSlotCount();
        _arrQuery       = make_unique<dtNavMeshQuery*[]>( _querySlotCount ); // 값 초기화 — 모두 nullptr
        ++_revision;
        return true;
    }

    void RecastNavMesh::freeQueries()
    {
        for ( uint32 slot = 0; slot < _querySlotCount; ++slot )
        {
            dtFreeNavMeshQuery( _arrQuery[slot] );
        }
        _arrQuery.reset();
        _querySlotCount = 0;
        scoped_lock<mutex> lock{ _sharedQueryMutex };
        dtFreeNavMeshQuery( _pSharedQuery );
        _pSharedQuery = nullptr;
    }

    void RecastNavMesh::shutdown()
    {
        freeQueries();
        _pTileCache.reset(); // 캐시는 내비메시 타일을 짓기만 한다 — 내비메시보다 먼저 놓아도 된다
        dtFreeNavMesh( _pNavMesh );
        _pNavMesh = nullptr;
        _grid     = NavTileGrid{};
        ++_revision;
    }

    AABB RecastNavMesh::computeTileBakeRegion( const int32 tileX, const int32 tileZ ) const
    {
        // 테두리는 `collectTilesOverlapping` 과 같다 — 이웃 기하가 이 타일 가장자리를 바꾼다.
        const float32 border = RecastNavMeshInternal::computeBakeBorder( _agentType );
        AABB          region = _grid.computeTileBounds( tileX, tileZ, -RecastNavMeshInternal::kUnboundedHeight, RecastNavMeshInternal::kUnboundedHeight );
        region._min._x -= border;
        region._min._z -= border;
        region._max._x += border;
        region._max._z += border;
        return region;
    }

    void RecastNavMesh::collectTilesOverlapping( const AABB& bounds, vector<int2>& outListTile ) const
    {
        outListTile.clear();
        const bool bNothingToQuery = _pNavMesh == nullptr || _grid._tileWorldSize <= 0.0f || bounds.isValid() == false;
        if ( bNothingToQuery )
            return;
        // 베이크 테두리(몸 반지름 + 3 셀)만큼 넓힌다. 이웃 타일의 기하가 이 타일 가장자리의 깎기를 바꾸기 때문이다.
        const float32 border = RecastNavMeshInternal::computeBakeBorder( _agentType );
        const int32   minX   = GridTopology::floorToCoordinate( ( bounds._min._x - border - _grid._origin._x ) / _grid._tileWorldSize );
        const int32   maxX   = GridTopology::floorToCoordinate( ( bounds._max._x + border - _grid._origin._x ) / _grid._tileWorldSize );
        const int32   minZ   = GridTopology::floorToCoordinate( ( bounds._min._z - border - _grid._origin._z ) / _grid._tileWorldSize );
        const int32   maxZ   = GridTopology::floorToCoordinate( ( bounds._max._z + border - _grid._origin._z ) / _grid._tileWorldSize );
        for ( int32 tileZ = MathUtil::max( 0, minZ ); tileZ <= MathUtil::min( _grid._tileCountZ - 1, maxZ ); ++tileZ )
        {
            for ( int32 tileX = MathUtil::max( 0, minX ); tileX <= MathUtil::min( _grid._tileCountX - 1, maxX ); ++tileX )
            {
                outListTile.push_back( int2{ tileX, tileZ } );
            }
        }
    }

    bool RecastNavMesh::bakeTile( const NavMeshGeometry& geometry, const vector<NavConvexVolume>* pListExtraVolume, int32 tileX, int32 tileZ,
                                  NavTileData& outTile ) const
    {
        using Internal = RecastNavMeshInternal;
        outTile._bytes.clear();
        outTile._tileX = tileX;
        outTile._tileZ = tileZ;
        if ( _pNavMesh == nullptr || _grid.containsTile( tileX, tileZ ) == false )
            return false;
        // 장애물 캐시는 장애물을 층에 베이크하지 않는다(층이 정적 몫이라 장애물이 움직이면 낡는다) — 장애물은 `addCacheObstacle` 로 넣는다.
        const bool bCacheWithObstacleVolumes = _pTileCache != nullptr && pListExtraVolume != nullptr && pListExtraVolume->empty() == false;
        if ( bCacheWithObstacleVolumes )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshUsesTileCache", "Navmesh '%#' uses the tile cache - obstacle volumes must go through addCacheObstacle, not the bake", _agentType._name.c_str() );
            return false;
        }

        const AABB     tileBounds = _grid.computeTileBounds( tileX, tileZ, _minY, _maxY );
        const rcConfig config     = Internal::makeConfig( _agentType, tileBounds, _minY, _maxY );

        vector<uint32> listTriangle;
        geometry.collectTriangles( float2{ config.bmin[0], config.bmin[2] }, float2{ config.bmax[0], config.bmax[2] }, listTriangle );
        if ( listTriangle.empty() )
            return true;

        rcContext              context( false );
        Internal::BuildScratch scratch;
        if ( scratch.buildCompactHeightfield( context, geometry, listTriangle, config ) == false )
            return false;
        if ( pListExtraVolume != nullptr )
            scratch.markConvexVolumes( context, *pListExtraVolume, _agentType._radius, config );

        // 장애물 캐시 — 여기까지(복셀화 · 깎기 · 정적 부피 칠하기)가 층에 남는 정적 몫이다. 층으로 나눠 묶음으로 낸다. 폴리곤은 끼울 때 · 장애물이 바뀔 때 캐시가 짓는다.
        if ( _pTileCache != nullptr )
            return RecastTileCache::tryMakeLayerPack( context, scratch.getCompact(), config, tileX, tileZ, Internal::collectLinksInTile( geometry, tileBounds ), outTile._bytes );

        return scratch.buildTileData( context, geometry, _agentType, config, tileBounds, tileX, tileZ, outTile );
    }

    bool RecastNavMesh::replaceTile( const NavTileData& tile )
    {
        if ( _pNavMesh == nullptr || _grid.containsTile( tile._tileX, tile._tileZ ) == false )
            return false;
        if ( _pTileCache != nullptr )
        {
            // 바이트는 층 묶음이다. 캐시가 옛 층 · 타일을 빼고 새 층에서 지금 장애물로 짓는다.
            // 실패해도 옛 묶음을 다시 지어 폴리곤 참조가 바뀌므로 번호는 늘 올린다.
            ++_revision;
            const bool bInstalled = _pTileCache->installPack( tile, *_pNavMesh );
            if ( _uniqueDisabledLinkID.empty() == false )
                applyLinkFlags( tile._tileX, tile._tileZ );
            return bInstalled;
        }
        // 바이트는 바깥 파일(쿠킹본 — 모드 팩이 실을 수 있다)에서 올 수 있다. Detour 에 넘기기 전에 보고, 틀리면 옛 타일을 건드리지 않는다.
        if ( tile._bytes.empty() == false && RecastNavMeshInternal::isWellFormedTile( tile ) == false )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.TileBytesMalformed", "내비메시 '%#' 타일 (%#, %#) 의 바이트(%# 바이트)가 Detour 타일의 꼴이 아니다 - 끼우지 않고 옛 타일을 둔다", _agentType._name.c_str(), tile._tileX,
                             tile._tileZ, tile._bytes.size() );
            return false;
        }
        // 새 바이트를 끼우지 못하면 옛 타일을 같은 참조(`lastRef`)로 되돌린다. 빈 자리로 두면 그 구역이 조용히 "경로 없음" 이 된다.
        // 옛 바이트는 Detour 가 쥐고(`DT_TILE_FREE_DATA`) 빼면서 놓으므로 먼저 베낀다. 막은 링크 표시도 폴리곤 칸이라 함께 돌아온다.
        const dtTileRef oldRef = _pNavMesh->getTileRefAt( tile._tileX, tile._tileZ, 0 );
        vector<uint8>   listOldByte;
        if ( oldRef != 0 )
        {
            const dtMeshTile* pOldTile = _pNavMesh->getTileByRef( oldRef );
            listOldByte.resize( static_cast<size_t>( pOldTile->dataSize ) );
            Memory::copy( listOldByte.data(), pOldTile->data, listOldByte.size() );
            _pNavMesh->removeTile( oldRef, nullptr, nullptr );
        }
        const auto addCopy = [this]( const vector<uint8>& bytes, dtTileRef lastRef ) -> bool
        {
            if ( _failingTileAddCount > 0 )
            {
                --_failingTileAddCount;
                return false;
            }
            uint8* pData = static_cast<uint8*>( dtAlloc( bytes.size(), DT_ALLOC_PERM ) );
            if ( pData == nullptr )
                return false;
            Memory::copy( pData, bytes.data(), bytes.size() );
            if ( dtStatusFailed( _pNavMesh->addTile( pData, static_cast<int32>( bytes.size() ), DT_TILE_FREE_DATA, lastRef, nullptr ) ) )
            {
                dtFree( pData );
                return false;
            }
            return true;
        };
        if ( tile._bytes.empty() == false && addCopy( tile._bytes, 0 ) == false )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshRejectedTileBytes", "Navmesh '%#' rejected tile (%#, %#) - the bytes are not a tile of this layout; the old tile stays", _agentType._name.c_str(), tile._tileX,
                             tile._tileZ );
            if ( oldRef != 0 && addCopy( listOldByte, oldRef ) == false )
            {
                ++_revision; // 옛 폴리곤 참조가 사라졌다
                SW_LOG_ERROR_ID( "RecastNavMesh.OldTileNotRestored", "Navmesh '%#' could not put back the old tile (%#, %#) - that area has no navmesh", _agentType._name.c_str(), tile._tileX, tile._tileZ );
            }
            return false;
        }
        ++_revision;
        if ( tile._bytes.empty() )
            return true;
        // 새 타일은 베이크한 표시(모두 열림)로 들어온다 — 막힌 링크를 다시 막는다.
        if ( _uniqueDisabledLinkID.empty() == false )
            applyLinkFlags( tile._tileX, tile._tileZ );
        return true;
    }

    void RecastNavMesh::applyLinkFlags( int32 tileX, int32 tileZ )
    {
        // 자리 하나에 층 여럿이 있을 수 있다(장애물 캐시). 다시 베이크는 층 0 하나뿐이다.
        const dtNavMesh* const pConst = _pNavMesh;
        const dtMeshTile*      arrTile[RecastTileCache::kTileQueryCapacity];
        const int32            tileCount = pConst->getTilesAt( tileX, tileZ, arrTile, static_cast<int32>( RecastTileCache::kTileQueryCapacity ) );
        for ( int32 tileIndex = 0; tileIndex < tileCount; ++tileIndex )
        {
            const dtMeshTile* const pTile = arrTile[tileIndex];
            if ( pTile == nullptr || pTile->header == nullptr )
                continue;
            const dtPolyRef base = pConst->getPolyRefBase( pTile );
            for ( int32 linkIndex = 0; linkIndex < pTile->header->offMeshConCount; ++linkIndex )
            {
                const dtOffMeshConnection& link      = pTile->offMeshCons[linkIndex];
                const dtPoly&              poly      = pTile->polys[link.poly];
                const bool                 bDisabled = _uniqueDisabledLinkID.count( link.userId ) > 0;
                const uint16               flags     = bDisabled ? static_cast<uint16>( 0 ) : RecastUtil::toPolyFlags( poly.getArea() );
                (void)_pNavMesh->setPolyFlags( base | static_cast<dtPolyRef>( link.poly ), flags ); // 참조는 방금 이 타일에서 만든 것이라 실패하지 않는다
            }
        }
    }

    void RecastNavMesh::applyLinkFlagsToAllTiles()
    {
        RecastNavMeshInternal::forEachLoadedTile( *_pNavMesh, [this]( const dtMeshTile& tile )
        {
            if ( tile.header->offMeshConCount > 0 )
                applyLinkFlags( tile.header->x, tile.header->y );
        } );
    }

    NavObstacleRef RecastNavMesh::addCacheObstacle( const NavCacheObstacleDesc& desc )
    {
        if ( _pTileCache == nullptr )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshDoesNotUse", "Navmesh '%#' does not use the tile cache (_obstacleMode) - the obstacle is not added", _agentType._name.c_str() );
            return 0;
        }
        return _pTileCache->addObstacle( desc );
    }

    void RecastNavMesh::removeCacheObstacle( NavObstacleRef obstacle )
    {
        if ( _pTileCache == nullptr )
        {
            SW_LOG_ERROR_ID( "RecastNavMesh.NavmeshDoesNotUse2", "Navmesh '%#' does not use the tile cache (_obstacleMode) - obstacle %# cannot be removed", _agentType._name.c_str(), obstacle );
            return;
        }
        _pTileCache->removeObstacle( obstacle );
    }

    bool RecastNavMesh::updateCacheObstacles( float32 deltaSeconds )
    {
        if ( _pTileCache == nullptr || _pNavMesh == nullptr )
            return false;
        if ( _pTileCache->update( deltaSeconds, *_pNavMesh ) == false )
            return false;
        ++_revision;
        // 캐시가 다시 지은 타일은 베이크한 표시(모두 열림)로 들어온다 — 막힌 링크를 다시 막는다.
        if ( _uniqueDisabledLinkID.empty() == false )
            applyLinkFlagsToAllTiles();
        return true;
    }

    void RecastNavMesh::setOffMeshLinkEnabled( uint32 linkID, bool bEnabled )
    {
        if ( linkID == 0 )
            return;
        const bool bChanged = bEnabled ? _uniqueDisabledLinkID.erase( linkID ) > 0 : _uniqueDisabledLinkID.insert( linkID ).second;
        if ( bChanged == false )
            return;
        ++_revision;
        if ( _pNavMesh == nullptr )
            return;
        applyLinkFlagsToAllTiles();
    }

    bool RecastNavMesh::isOffMeshLinkEnabled( uint32 linkID ) const
    {
        return _uniqueDisabledLinkID.count( linkID ) == 0;
    }

    void RecastNavMesh::collectTiles( vector<NavTileData>& outListTile ) const
    {
        outListTile.clear();
        if ( _pNavMesh == nullptr )
            return;
        // 장애물 캐시의 쿠킹 바이트는 층 묶음이다(장애물 없이 굽은 정적 몫 — 읽은 쪽이 `replaceTile` 로 끼운다).
        if ( _pTileCache != nullptr )
        {
            _pTileCache->collectPacks( outListTile );
            return;
        }
        for ( int32 tileZ = 0; tileZ < _grid._tileCountZ; ++tileZ )
        {
            for ( int32 tileX = 0; tileX < _grid._tileCountX; ++tileX )
            {
                const dtMeshTile* pTile            = _pNavMesh->getTileAt( tileX, tileZ, 0 );
                const bool        bTileDataMissing = pTile == nullptr || pTile->header == nullptr || pTile->data == nullptr;
                if ( bTileDataMissing )
                    continue;
                NavTileData tile;
                tile._tileX = tileX;
                tile._tileZ = tileZ;
                tile._bytes.assign( pTile->data, pTile->data + pTile->dataSize );
                outListTile.push_back( std::move( tile ) );
            }
        }
    }

    bool RecastNavMesh::collectClusterGraph( NavClusterGraph& outGraph ) const
    {
        outGraph.clear();
        if ( _pNavMesh == nullptr )
            return false;
        const dtNavMesh* const pConst    = _pNavMesh;
        const uint32           kNoIndex  = NavClusterGraph::kNoCluster;
        const int32            maxTiles  = pConst->getMaxTiles();
        const int32            maxLayers = static_cast<int32>( RecastTileCache::kTileQueryCapacity );
        // ① 폴리곤마다 전역 자리를 매긴다 — 타일 자리(Z, X) 순, 한 자리의 층들은 함께(장애물 캐시는 자리 하나에 층 여럿).
        vector<uint32>            listTileBase( static_cast<size_t>( maxTiles ), kNoIndex );
        vector<const dtMeshTile*> listOrderedTile;
        vector<const dtMeshTile*> listLayer( static_cast<size_t>( maxLayers ), nullptr );
        uint32                    polyCount = 0;
        for ( int32 tileZ = 0; tileZ < _grid._tileCountZ; ++tileZ )
        {
            for ( int32 tileX = 0; tileX < _grid._tileCountX; ++tileX )
            {
                const int32 layerCount = pConst->getTilesAt( tileX, tileZ, listLayer.data(), maxLayers );
                for ( int32 layerIndex = 0; layerIndex < layerCount; ++layerIndex )
                {
                    const dtMeshTile* pTile       = listLayer[static_cast<size_t>( layerIndex )];
                    const bool        bHasPolygon = pTile != nullptr && pTile->header != nullptr && pTile->header->polyCount != 0;
                    if ( bHasPolygon == false )
                        continue;
                    unsigned int salt      = 0;
                    unsigned int tileIndex = 0;
                    unsigned int polyIndex = 0;
                    pConst->decodePolyId( pConst->getPolyRefBase( pTile ), salt, tileIndex, polyIndex );
                    listTileBase[tileIndex] = polyCount;
                    listOrderedTile.push_back( pTile );
                    polyCount += static_cast<uint32>( pTile->header->polyCount );
                }
            }
        }
        // 폴리 참조 → 전역 자리(끼운 타일이 아니면 없음)와 그 타일입니다.
        const auto toGlobal = [&]( dtPolyRef ref, const dtMeshTile*& outTile ) -> uint32
        {
            unsigned int salt      = 0;
            unsigned int tileIndex = 0;
            unsigned int polyIndex = 0;
            pConst->decodePolyId( ref, salt, tileIndex, polyIndex );
            outTile               = static_cast<int32>( tileIndex ) < maxTiles ? pConst->getTile( static_cast<int32>( tileIndex ) ) : nullptr;
            const bool bTileKnown = outTile != nullptr && outTile->header != nullptr && listTileBase[tileIndex] != kNoIndex;
            if ( bTileKnown == false || static_cast<int32>( polyIndex ) >= outTile->header->polyCount )
                return kNoIndex;
            return listTileBase[tileIndex] + polyIndex;
        };
        // ② 같은 타일 자리 안의 이음(내부 이음 · 같은 자리의 링크)으로 덩어리를 묶는다(합집합 찾기).
        UnionFind                     polySets( polyCount );
        vector<NavClusterGraph::Link> listCrossLink; // 다른 타일 자리로 가는 이음 — 아직 폴리곤 자리다. 덩어리를 매긴 뒤 클러스터 자리로 바꾼다
        uint32                        base = 0;
        for ( const dtMeshTile* pTile : listOrderedTile )
        {
            for ( int32 polyIndex = 0; polyIndex < pTile->header->polyCount; ++polyIndex )
            {
                const dtPoly& poly = pTile->polys[polyIndex];
                for ( unsigned int linkIndex = poly.firstLink; linkIndex != DT_NULL_LINK; linkIndex = pTile->links[linkIndex].next )
                {
                    const dtMeshTile* pTarget = nullptr;
                    const uint32      target  = toGlobal( pTile->links[linkIndex].ref, pTarget );
                    if ( target == kNoIndex )
                        continue;
                    const uint32 source = base + static_cast<uint32>( polyIndex );
                    if ( pTarget->header->x == pTile->header->x && pTarget->header->y == pTile->header->y )
                        polySets.unite( source, target );
                    else
                        listCrossLink.push_back( NavClusterGraph::Link{ source, target } );
                }
            }
            base += static_cast<uint32>( pTile->header->polyCount );
        }
        // ③ 타일 자리마다 덩어리를 클러스터로 — 중심은 덩어리의 걷는 폴리곤 중심 평균에 가장 가까운 걷는 폴리곤 중심이다(오목한 덩어리에서도 내비메시 위 점).
        vector<uint32>                   listRootCluster( polyCount, kNoIndex );
        vector<uint32>                   listPolyCluster( polyCount, kNoIndex );
        vector<float3>                   listPolyCenter( polyCount );
        vector<uint8>                    listPolyWalkable( polyCount, 0 );
        vector<NavClusterGraph::Cluster> listCluster;
        vector<float3>                   listSum;
        vector<uint32>                   listWalkableCount;
        size_t                           groupBegin = 0;
        base                                        = 0;
        while ( groupBegin < listOrderedTile.size() )
        {
            const int32  tileX        = listOrderedTile[groupBegin]->header->x;
            const int32  tileZ        = listOrderedTile[groupBegin]->header->y;
            const uint32 groupBase    = base;
            const size_t firstCluster = listCluster.size();
            size_t       groupEnd     = groupBegin;
            for ( ; groupEnd < listOrderedTile.size() && listOrderedTile[groupEnd]->header->x == tileX && listOrderedTile[groupEnd]->header->y == tileZ; ++groupEnd )
            {
                const dtMeshTile* pTile = listOrderedTile[groupEnd];
                for ( int32 polyIndex = 0; polyIndex < pTile->header->polyCount; ++polyIndex )
                {
                    const dtPoly& poly   = pTile->polys[polyIndex];
                    const uint32  global = base + static_cast<uint32>( polyIndex );
                    const uint32  root   = polySets.findRoot( global );
                    if ( listRootCluster[root] == kNoIndex )
                    {
                        listRootCluster[root] = static_cast<uint32>( listCluster.size() );
                        NavClusterGraph::Cluster cluster{};
                        cluster._tileX = tileX;
                        cluster._tileZ = tileZ;
                        listCluster.push_back( cluster );
                        listSum.push_back( float3{} );
                        listWalkableCount.push_back( 0 );
                    }
                    const uint32 clusterIndex = listRootCluster[root];
                    listPolyCluster[global]   = clusterIndex;
                    float3 center{};
                    for ( uint32 vertexIndex = 0; vertexIndex < poly.vertCount; ++vertexIndex )
                    {
                        center = center + float3( &pTile->verts[static_cast<size_t>( poly.verts[vertexIndex] ) * 3] );
                    }
                    listPolyCenter[global] = center * ( 1.0f / static_cast<float32>( poly.vertCount > 0 ? poly.vertCount : 1 ) );
                    if ( poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION )
                        continue; // 링크 폴리곤은 걷는 면이 아니다 — 중심을 고르는 데 넣지 않는다
                    listPolyWalkable[global]        = 1;
                    listSum[clusterIndex]           = listSum[clusterIndex] + listPolyCenter[global];
                    listWalkableCount[clusterIndex] = listWalkableCount[clusterIndex] + 1u;
                }
                base += static_cast<uint32>( pTile->header->polyCount );
            }
            for ( size_t clusterIndex = firstCluster; clusterIndex < listCluster.size(); ++clusterIndex )
            {
                const bool   bHasWalkable = listWalkableCount[clusterIndex] > 0;
                const float3 average      = bHasWalkable ? listSum[clusterIndex] * ( 1.0f / static_cast<float32>( listWalkableCount[clusterIndex] ) ) : float3{};
                float32      best         = MathUtil::kMaxFloat;
                for ( uint32 global = groupBase; global < base; ++global )
                {
                    // 걷는 폴리곤이 없는 덩어리(링크 폴리곤뿐)는 그 링크 폴리곤 중심을 쓴다.
                    const bool bCandidate = listPolyCluster[global] == clusterIndex && ( bHasWalkable == false || listPolyWalkable[global] != 0 );
                    if ( bCandidate == false )
                        continue;
                    const float32 distanceSquared = float3::getDistanceSquared( listPolyCenter[global], average );
                    if ( distanceSquared < best )
                    {
                        best                              = distanceSquared;
                        listCluster[clusterIndex]._center = listPolyCenter[global];
                    }
                }
            }
            groupBegin = groupEnd;
        }
        // ④ 다른 타일 자리로 가는 이음을 클러스터 사이 간선으로.
        for ( NavClusterGraph::Link& link : listCrossLink )
        {
            link._from = listPolyCluster[link._from];
            link._to   = listPolyCluster[link._to];
        }
        return outGraph.build( std::move( listCluster ), listCrossLink );
    }

    uint32 RecastNavMesh::getLoadedTileCount() const
    {
        if ( _pNavMesh == nullptr )
            return 0;
        uint32 count = 0;
        RecastNavMeshInternal::forEachLoadedTile( *_pNavMesh, [&count]( const dtMeshTile& )
        { ++count; } );
        return count;
    }

    uint32 RecastNavMesh::getPolygonCount() const
    {
        if ( _pNavMesh == nullptr )
            return 0;
        uint32 count = 0;
        RecastNavMeshInternal::forEachLoadedTile( *_pNavMesh, [&count]( const dtMeshTile& tile )
        { count += static_cast<uint32>( tile.header->polyCount ); } );
        return count;
    }

    // 잠갔는지가 값(`outLocked`)으로 `releaseQuery` 에 건너가는 조건부 잠금이라 잠금 분석이 따라가지 못한다.
    SW_NO_THREAD_SAFETY_ANALYSIS dtNavMeshQuery* RecastNavMesh::acquireQuery( uint8& outLocked ) const
    {
        using Internal = RecastNavMeshInternal;
        outLocked      = SW_FALSE;
        if ( _pNavMesh == nullptr )
            return nullptr;
        const uint32 slot = EngineThreadAccess::getParallelScratchSlot();
        if ( slot < _querySlotCount )
        {
            dtNavMeshQuery*& pQuery = _arrQuery[slot];
            if ( pQuery == nullptr )
                pQuery = Internal::createQuery( _pNavMesh );
            return pQuery;
        }
        _sharedQueryMutex.lock();
        outLocked = SW_TRUE;
        if ( _pSharedQuery == nullptr )
            _pSharedQuery = Internal::createQuery( _pNavMesh );
        return _pSharedQuery;
    }

    SW_NO_THREAD_SAFETY_ANALYSIS void RecastNavMesh::releaseQuery( uint8 bLocked ) const
    {
        if ( bLocked == SW_TRUE )
            _sharedQueryMutex.unlock();
    }

    void RecastNavMesh::applyQueryFilter( const NavQueryFilter& filter, dtQueryFilter& outFilter )
    {
        for ( uint32 areaIndex = 0; areaIndex < NavigationConstant::kMaxAreaCount; ++areaIndex )
        {
            outFilter.setAreaCost( static_cast<int32>( areaIndex + 1 ), filter._arrAreaCost[areaIndex] );
        }
        outFilter.setIncludeFlags( filter._includeAreaMask );
        outFilter.setExcludeFlags( filter._excludeAreaMask );
    }

    bool RecastNavMesh::tryGetNearestPoint( const float3& position, const float3& searchExtent, const NavQueryFilter& filter, NavLocation& outLocation ) const
    {
        outLocation = NavLocation{};
        const ScopedQuery query{ *this };
        if ( query.get() == nullptr )
            return false;
        dtQueryFilter detourFilter;
        applyQueryFilter( filter, detourFilter );
        float32         arrNearest[3]{};
        const dtPolyRef polyRef = RecastNavMeshInternal::findPolyInBox( query.get(), position, searchExtent, detourFilter, arrNearest );
        if ( polyRef == 0 )
            return false;
        outLocation._position = float3( arrNearest );
        outLocation._poly     = RecastUtil::toNavPolyRef( polyRef );
        return true;
    }

    NavPathStatus RecastNavMesh::findPath( const float3& start, const float3& end, const float3& searchExtent, const NavQueryFilter& filter, NavPath& outPath ) const
    {
        using Internal = RecastNavMeshInternal;
        outPath._listPoint.clear();
        outPath._listLinkCrossing.clear();
        outPath._status    = NavPathStatus::Failed;
        outPath._polyCount = 0;
        const ScopedQuery     query{ *this };
        dtNavMeshQuery* const pQuery = query.get();
        if ( pQuery == nullptr )
            return NavPathStatus::Failed;
        dtQueryFilter detourFilter;
        applyQueryFilter( filter, detourFilter );
        float32   arrStart[3]{};
        float32   arrEnd[3]{};
        dtPolyRef startRef = Internal::findPolyInBox( pQuery, start, searchExtent, detourFilter, arrStart );
        dtPolyRef endRef   = Internal::findPolyInBox( pQuery, end, searchExtent, detourFilter, arrEnd );
        if ( startRef == 0 || endRef == 0 )
            return NavPathStatus::Failed;
        dtPolyRef      arrPoly[Internal::kMaxPathPolyCount]{};
        int32          polyCount = 0;
        const dtStatus status    = pQuery->findPath( startRef, endRef, arrStart, arrEnd, &detourFilter, arrPoly, &polyCount, Internal::kMaxPathPolyCount );
        if ( dtStatusFailed( status ) || polyCount == 0 )
            return NavPathStatus::Failed;
        // 끝 폴리곤에 닿지 못했으면(막혔거나 노드 상한에 걸렸으면) 닿은 마지막 폴리곤에서 끝에 가장 가까운 점까지만 간다.
        const bool bPartial = dtStatusDetail( status, DT_PARTIAL_RESULT ) || arrPoly[polyCount - 1] != endRef;
        float32    arrGoal[3]{ arrEnd[0], arrEnd[1], arrEnd[2] };
        if ( bPartial )
            (void)pQuery->closestPointOnPoly( arrPoly[polyCount - 1], arrEnd, arrGoal, nullptr );

        constexpr int32 kMaxStraight = static_cast<int32>( NavigationConstant::kMaxPathPointCount );
        float32         arrStraight[kMaxStraight * 3]{};
        uint8           arrStraightFlag[kMaxStraight]{};
        dtPolyRef       arrStraightPoly[kMaxStraight]{};
        int32           straightCount  = 0;
        const dtStatus  straightStatus = pQuery->findStraightPath( arrStart, arrGoal, arrPoly, polyCount, arrStraight, arrStraightFlag, arrStraightPoly,
                                                                   &straightCount, kMaxStraight, 0 );
        if ( dtStatusFailed( straightStatus ) || straightCount == 0 )
            return NavPathStatus::Failed;
        outPath._listPoint.reserve( static_cast<size_t>( straightCount ) );
        for ( int32 pointIndex = 0; pointIndex < straightCount; ++pointIndex )
        {
            outPath._listPoint.push_back( float3( &arrStraight[static_cast<ptrdiff_t>( pointIndex ) * 3] ) );
            // 링크에 오르는 점이다 — 그 점의 폴리곤이 링크 폴리곤이다. 링크 번호는 그 링크의 사용자 번호다.
            if ( ( arrStraightFlag[pointIndex] & DT_STRAIGHTPATH_OFFMESH_CONNECTION ) == 0 )
                continue;
            const dtOffMeshConnection* pLink = _pNavMesh->getOffMeshConnectionByRef( arrStraightPoly[pointIndex] );
            outPath._listLinkCrossing.push_back( NavPath::LinkCrossing{ static_cast<uint32>( pointIndex ), pLink != nullptr ? pLink->userId : 0u } );
        }
        outPath._polyCount    = static_cast<uint32>( polyCount );
        const bool bTruncated = dtStatusDetail( straightStatus, DT_BUFFER_TOO_SMALL );
        outPath._status       = ( bPartial || bTruncated ) ? NavPathStatus::Partial : NavPathStatus::Complete;
        return outPath._status;
    }

    bool RecastNavMesh::raycast( const float3& start, const float3& end, const float3& searchExtent, const NavQueryFilter& filter, NavRaycastHit& outHit ) const
    {
        outHit = NavRaycastHit{};
        const ScopedQuery     query{ *this };
        dtNavMeshQuery* const pQuery = query.get();
        if ( pQuery == nullptr )
            return false;
        dtQueryFilter detourFilter;
        applyQueryFilter( filter, detourFilter );
        float32         arrStart[3]{};
        const dtPolyRef startRef = RecastNavMeshInternal::findPolyInBox( pQuery, start, searchExtent, detourFilter, arrStart );
        if ( startRef == 0 )
            return false;
        float32        hitFraction = 0.0f;
        float32        arrNormal[3]{};
        dtPolyRef      arrVisited[RecastNavMeshInternal::kMaxPathPolyCount]{};
        int32          visitedCount = 0;
        const dtStatus status       = pQuery->raycast( startRef, arrStart, end.data(), &detourFilter, &hitFraction, arrNormal, arrVisited, &visitedCount,
                                                       RecastNavMeshInternal::kMaxPathPolyCount );
        if ( dtStatusFailed( status ) )
            return false;
        const float3 from = float3( arrStart );
        if ( hitFraction > 1.0f )
        {
            outHit._position = end;
            outHit._fraction = 1.0f;
            return true;
        }
        outHit._bHit     = true;
        outHit._fraction = hitFraction;
        outHit._position = from + ( end - from ) * hitFraction;
        outHit._normal   = float3( arrNormal );
        return true;
    }

    unique_ptr<INavCrowd> RecastNavMesh::createCrowd( uint32 maxAgentCount, float32 maxAgentRadius )
    {
        if ( _pNavMesh == nullptr )
            return nullptr;
        unique_ptr<DetourNavCrowd> pCrowd = make_unique<DetourNavCrowd>();
        if ( pCrowd->initialize( *this, maxAgentCount, maxAgentRadius ) == false )
            return nullptr;
        return pCrowd;
    }

    void RecastNavMesh::drawDebug( IPhysicsDebugRenderer& renderer, const float4& color ) const
    {
        if ( _pNavMesh == nullptr )
            return;
        // 폴리곤 테두리는 걸을 면의 바깥 경계를 진하게, 안쪽 이음을 옅게 그린다. 바닥과 겹쳐 깜빡이지 않게 조금 띄운다.
        const float4 innerColor{ color._x, color._y, color._z, color._w * RecastNavMeshInternal::kInnerEdgeAlpha };
        const float3 kLift{ 0.0f, 0.05f, 0.0f };
        RecastNavMeshInternal::forEachLoadedTile( *_pNavMesh, [&renderer, &color, &innerColor, &kLift]( const dtMeshTile& tile )
        {
            const dtMeshTile* const pTile = &tile;
            for ( int32 polyIndex = 0; polyIndex < pTile->header->polyCount; ++polyIndex )
            {
                const dtPoly& poly = pTile->polys[polyIndex];
                if ( poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION )
                    continue;
                for ( int32 edgeIndex = 0; edgeIndex < poly.vertCount; ++edgeIndex )
                {
                    const int32  nextIndex = ( edgeIndex + 1 ) % poly.vertCount;
                    const float3 from      = float3( &pTile->verts[static_cast<size_t>( poly.verts[edgeIndex] ) * 3] ) + kLift;
                    const float3 to        = float3( &pTile->verts[static_cast<size_t>( poly.verts[nextIndex] ) * 3] ) + kLift;
                    const bool   bBoundary = poly.neis[edgeIndex] == 0;
                    renderer.drawLine( from, to, bBoundary ? color : innerColor );
                }
            }
            // 오프 메시 링크는 두 끝을 연결하는 활로 그린다. 막힌 링크(표시 0)는 빨강이다.
            const float4 kBlockedColor{ 1.0f, 0.15f, 0.1f, color._w };
            for ( int32 linkIndex = 0; linkIndex < pTile->header->offMeshConCount; ++linkIndex )
            {
                const dtOffMeshConnection& link   = pTile->offMeshCons[linkIndex];
                const float3               start  = float3( &link.pos[0] ) + kLift;
                const float3               end    = float3( &link.pos[3] ) + kLift;
                const float32              height = ( end - start ).getLength() * RecastNavMeshInternal::kLinkArcHeightRatio;
                const bool                 bOpen  = pTile->polys[link.poly].flags != 0;
                float3                     from   = start;
                for ( uint32 segment = 1; segment <= RecastNavMeshInternal::kLinkArcSegmentCount; ++segment )
                {
                    const float32 ratio = static_cast<float32>( segment ) / static_cast<float32>( RecastNavMeshInternal::kLinkArcSegmentCount );
                    const float3  to    = start + ( end - start ) * ratio + float3{ 0.0f, height * MathUtil::kUnitArcScale * ratio * ( 1.0f - ratio ), 0.0f };
                    renderer.drawLine( from, to, bOpen ? color : kBlockedColor );
                    from = to;
                }
            }
        } );
    }

    void RecastNavMesh::collectDebugTriangles( vector<float3>& outListCorner, vector<uint8>& outListArea ) const
    {
        outListCorner.clear();
        outListArea.clear();
        if ( _pNavMesh == nullptr )
            return;
        RecastNavMeshInternal::forEachLoadedTile( *_pNavMesh, [&outListCorner, &outListArea]( const dtMeshTile& tile )
        {
            const dtMeshTile* const pTile = &tile;
            for ( int32 polyIndex = 0; polyIndex < pTile->header->polyCount; ++polyIndex )
            {
                const dtPoly& poly = pTile->polys[polyIndex];
                if ( poly.getType() == DT_POLYTYPE_OFFMESH_CONNECTION || pTile->detailMeshes == nullptr )
                    continue;
                // 디테일 삼각형이다. 꼭짓점 번호가 폴리곤 꼭짓점 수보다 작으면 폴리곤 꼭짓점이고, 아니면 디테일 꼭짓점이다.
                const dtPolyDetail& detail = pTile->detailMeshes[polyIndex];
                const uint8         area   = poly.getArea();
                const uint8         engine = ( 1 <= area && area <= NavigationConstant::kMaxAreaCount ) ? static_cast<uint8>( area - 1 ) : 0;
                for ( uint32 triangleIndex = 0; triangleIndex < detail.triCount; ++triangleIndex )
                {
                    const uint8* pTriangle = &pTile->detailTris[static_cast<size_t>( detail.triBase + triangleIndex ) * 4];
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        const uint8    vertex = pTriangle[corner];
                        const float32* pPoint = vertex < poly.vertCount ? &pTile->verts[static_cast<size_t>( poly.verts[vertex] ) * 3]
                                                                        : &pTile->detailVerts[static_cast<size_t>( detail.vertBase + vertex - poly.vertCount ) * 3];
                        outListCorner.push_back( float3( pPoint ) );
                    }
                    outListArea.push_back( engine );
                }
            }
        } );
    }

    const utf8* NavMeshBackend::getBackendName()
    {
        return "recast";
    }

    uint32 NavMeshBackend::getBackendFormatVersion()
    {
        // Detour 타일 바이트의 버전(DT_NAVMESH_VERSION)과 폴리 참조 폭이다. 참조 폭은 타일 바이트 안의 링크 배열 크기(`dtLink`)를 바꾸는데
        // DT_NAVMESH_VERSION 은 그대로라 따로 싣는다 — 32 비트 참조로 구운 옛 쿠킹본은 읽기에서 거절된다(감사 S-6).
        return static_cast<uint32>( DT_NAVMESH_VERSION ) * RecastNavMeshInternal::kBackendVersionDetourScale + RecastNavMeshInternal::kPolyRefBitCount;
    }

    unique_ptr<INavMesh> NavMeshBackend::createNavMesh()
    {
        return make_unique<RecastNavMesh>();
    }
} // namespace sw
