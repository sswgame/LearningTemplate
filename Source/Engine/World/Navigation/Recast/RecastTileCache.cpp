#include "pch.h"

#include "Engine/World/Navigation/Recast/RecastTileCache.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Recast/RecastUtil.h"

#include <recastnavigation/DetourAlloc.h>
#include <recastnavigation/DetourNavMesh.h>
#include <recastnavigation/DetourNavMeshBuilder.h>
#include <recastnavigation/DetourTileCache.h>
#include <recastnavigation/DetourTileCacheBuilder.h>
#include <recastnavigation/Recast.h>

namespace sw
{
    namespace
    {
        struct RecastTileCacheInternal
        {
            static constexpr uint32 kAllocationAlignmentMask = 15u;

            /** @brief 층 묶음 바이트의 머리(`SWTC`)와 형식 버전입니다. */
            static constexpr FormatDesc kPackFormat{ "SWTC" };
            /** @brief 층에서 짓는 동안 쓰는 임시 메모리 상한(바이트)입니다. 가장 큰 타일(255 셀, `NavAgentTypeDef::_tileSize` 의 Max)의 층도 담는다. */
            static constexpr size_t kBuildScratchBytes = 4u * constant::memory::kBytesPerMegabyte;
            /** @brief 층 머리(`dtTileCacheLayerHeader`)의 폭 · 높이 · 경계 칸이 담는 가장 큰 셀 좌표입니다(unsigned char). */
            static constexpr int32 kMaxLayerCellCoord = 255;

            /** @brief 층 @p layer 의 크기 · 경계가 층 머리의 unsigned char 칸에 잘리지 않고 들어가면 true 입니다. */
            static bool isWithinLayerHeader( const rcHeightfieldLayer& layer )
            {
                for ( const int32 value : { layer.width, layer.height, layer.minx, layer.maxx, layer.miny, layer.maxy } )
                {
                    if ( value < 0 || value > kMaxLayerCellCoord )
                        return false;
                }
                return true;
            }

            /** @brief 층 묶음 하나를 풀어 낸 것입니다 — 층 바이트(가리키기만 한다)와 링크입니다. */
            struct ParsedPack
            {
                vector<const uint8*>   _listLayer;
                vector<int32>          _listLayerSize;
                vector<NavOffMeshLink> _listLink;
            };

            /** @brief 층 격자 하나가 싣는 칸 배열 수(높이 · 영역 · 연결 차례)와 그 가운데 연결 배열의 번호입니다(`dtBuildTileCacheLayer`). */
            static constexpr size_t kLayerGridCount      = 3;
            static constexpr size_t kLayerConnectionGrid = 2;
            /** @brief 층 칸의 연결 방향 넷이 가리키는 이웃 칸의 차이입니다 — 연결 비트 n 이 방향 n 이다(Detour `getDirOffsetX` · `getDirOffsetY`: -x, +y, +x, -y). */
            static constexpr int2 kArrConnectionOffset[] = {
                int2{-1,  0},
                int2{ 0,  1},
                int2{ 1,  0},
                int2{ 0, -1}
            };
            /** @brief 묶음 하나가 싣는 링크 수의 상한입니다. Detour 가 링크 폴리곤 번호를 unsigned short 로 적는다(`dtOffMeshConnection::poly`). */
            static constexpr uint32 kMaxPackLinkCount = 0xffff;

            /**
             * @brief 층 바이트가 Detour 타일 캐시가 주소 계산에 쓰는 칸까지 맞으면 true 입니다. 묶음 @p pack 의 @p layerIndex 번째 층이다.
             * @details 캐시는 머리의 표 · 판만 보고(`dtTileCache::addTile`), 풀 때 폭 × 높이로 격자를 잡고 남은 바이트를 통째로 베끼며(`dtDecompressTileCacheLayer` — 압축기가 그대로 싣는 것이라
             *          길이가 곧 격자 셋이다), 윤곽 걷기는 칸의 연결 비트를 믿고 이웃 칸으로 넘어간다(`walkContour` · `getNeighbourReg`) — Detour 1.6.0 `DetourTileCache.cpp` ·
             *          `DetourTileCacheBuilder.cpp`. 쿠킹본은 모드 팩이 실을 수 있는 바깥 파일이라 끼우기 전에 본다. 보는 것: 길이 = 머리 + 격자 셋, 자리(타일 x · z · 층 번호 —
             *          메시 처리기가 이 자리로 묶음 표를 읽는다), 경계의 크기, 격자 밖을 가리키는 연결 비트가 없음(Recast 는 층 안의 이웃에만 연결 비트를 세운다).
             */
            [[nodiscard]] static bool isWellFormedLayer( const uint8* pLayer, uint32 layerSize, const NavTileData& pack, uint32 layerIndex )
            {
                static_assert( sizeof( dtTileCacheLayerHeader ) % 4 == 0, "Detour 는 층 머리를 4 바이트로 맞춘다(dtAlign4) - 머리 크기가 4 의 배수라야 격자가 머리 바로 뒤다" );
                ByteReader                   reader{ pLayer, layerSize };
                const dtTileCacheLayerHeader header    = reader.readPod<dtTileCacheLayerHeader>();
                const size_t                 cellCount = static_cast<size_t>( header.width ) * header.height;
                const uint8* const           pGrid     = reader.readView( cellCount * kLayerGridCount );
                if ( reader.isFullyRead() == false )
                    return false;
                const bool bFormat = header.magic == DT_TILECACHE_MAGIC && header.version == DT_TILECACHE_VERSION;
                const bool bPlace  = header.tx == pack._tileX && header.ty == pack._tileZ && header.tlayer == static_cast<int32>( layerIndex );
                if ( bFormat == false || bPlace == false )
                    return false;
                for ( const float32 value : { header.bmin[0], header.bmin[1], header.bmin[2], header.bmax[0], header.bmax[1], header.bmax[2] } )
                {
                    if ( RecastUtil::isCoordinate( value ) == false )
                        return false;
                }
                // 켜진 연결 비트는 격자 안의 이웃만 가리킨다 — 가장자리 칸의 바깥 방향 비트는 꺼져 있어야 한다.
                const uint8* const pConnection = pGrid + cellCount * kLayerConnectionGrid;
                for ( int32 y = 0; y < header.height; ++y )
                {
                    for ( int32 x = 0; x < header.width; ++x )
                    {
                        const uint8 connection = pConnection[static_cast<size_t>( y ) * header.width + static_cast<size_t>( x )];
                        for ( uint32 direction = 0; direction < SW_COUNT_OF( kArrConnectionOffset ); ++direction )
                        {
                            const int32 neighbourX = x + kArrConnectionOffset[direction]._x;
                            const int32 neighbourY = y + kArrConnectionOffset[direction]._y;
                            const bool  bConnected = ( connection & ( 1u << direction ) ) != 0;
                            const bool  bInsideX   = 0 <= neighbourX && neighbourX < header.width;
                            const bool  bInsideY   = 0 <= neighbourY && neighbourY < header.height;
                            const bool  bInside    = bInsideX && bInsideY;
                            if ( bConnected && bInside == false )
                                return false;
                        }
                    }
                }
                return true;
            }

            /**
             * @brief 층 묶음 @p pack 의 바이트를 풉니다. 형식이 틀리거나 층 · 링크가 Detour 에 넘길 꼴이 아니면(`isWellFormedLayer`, 좌표가 아닌 링크 끝점) false 입니다.
             * @details 층은 묶음에 적힌 차례가 곧 층 번호다(`tryMakeLayerPack`).
             */
            [[nodiscard]] static bool parsePack( const NavTileData& pack, ParsedPack& outPack )
            {
                outPack                    = ParsedPack{};
                const vector<uint8>& bytes = pack._bytes;
                // 값은 호스트 바이트 그대로다 — 같은 기계의 쿠킹 · 실행이 읽는다.
                ByteReader   reader{ bytes.data(), bytes.size() };
                const uint32 magic      = reader.readPod<uint32>();
                const uint32 version    = reader.readPod<uint32>();
                const uint32 layerCount = reader.readPod<uint32>();
                if ( reader.hasFailed() )
                    return false;
                const bool bWrongHeader = kPackFormat.check( magic, version ).has_value() == false || layerCount > NavigationConstant::kMaxCacheLayerCount;
                if ( bWrongHeader )
                    return false;
                for ( uint32 layerIndex = 0; layerIndex < layerCount; ++layerIndex )
                {
                    const uint32       layerSize = reader.readPod<uint32>();
                    const uint8* const pLayer    = reader.readView( layerSize );
                    if ( reader.hasFailed() || isWellFormedLayer( pLayer, layerSize, pack, layerIndex ) == false )
                        return false;
                    outPack._listLayer.push_back( pLayer );
                    outPack._listLayerSize.push_back( static_cast<int32>( layerSize ) ); // 층 길이는 머리 + 격자 셋(한 변 255 칸까지)이라 int32 안이다
                }
                const uint32 linkCount = reader.readPod<uint32>();
                if ( linkCount > kMaxPackLinkCount )
                    return false;
                for ( uint32 linkIndex = 0; linkIndex < linkCount && reader.hasFailed() == false; ++linkIndex )
                {
                    NavOffMeshLink link;
                    link._start          = reader.readPod<decltype( link._start )>();
                    link._end            = reader.readPod<decltype( link._end )>();
                    link._radius         = reader.readPod<decltype( link._radius )>();
                    link._userID         = reader.readPod<decltype( link._userID )>();
                    link._area           = reader.readPod<decltype( link._area )>();
                    link._bBidirectional = reader.readPod<decltype( link._bBidirectional )>();
                    // 끝점 · 반지름은 Detour 타일의 좌표가 된다 — 타일 바이트와 같은 크기 규칙을 지나야 한다.
                    for ( const float32 value : { link._start._x, link._start._y, link._start._z, link._end._x, link._end._y, link._end._z, link._radius } )
                    {
                        if ( RecastUtil::isCoordinate( value ) == false )
                            return false;
                    }
                    outPack._listLink.push_back( link );
                }
                return reader.isFullyRead();
            }
        };

        /** @brief 층을 그대로 싣는 압축기입니다(파일 머리말 — 코덱을 더 들이지 않는다). */
        struct RecastTileCacheNullCompressor final : public dtTileCacheCompressor
        {
            int32 maxCompressedSize( const int32 bufferSize ) override { return bufferSize; }

            dtStatus compress( const uint8* pBuffer, const int32 bufferSize, uint8* pCompressed, const int32 maxCompressedSize, int32* pCompressedSize ) override
            {
                if ( bufferSize > maxCompressedSize )
                    return DT_FAILURE | DT_BUFFER_TOO_SMALL;
                Memory::copy( pCompressed, pBuffer, static_cast<size_t>( bufferSize ) );
                *pCompressedSize = bufferSize;
                return DT_SUCCESS;
            }

            dtStatus decompress( const uint8* pCompressed, const int32 compressedSize, uint8* pBuffer, const int32 maxBufferSize, int32* pBufferSize ) override
            {
                if ( compressedSize > maxBufferSize )
                    return DT_FAILURE | DT_BUFFER_TOO_SMALL;
                Memory::copy( pBuffer, pCompressed, static_cast<size_t>( compressedSize ) );
                *pBufferSize = compressedSize;
                return DT_SUCCESS;
            }
        };

        /** @brief 층에서 짓는 동안의 임시 메모리입니다(한 번 짓고 비운다 — Recast 샘플의 선형 할당기). 모자라면 nullptr 이고 그 타일 짓기가 실패한다. */
        struct RecastTileCacheLinearAllocator final : public dtTileCacheAlloc
        {
            vector<uint8> _buffer;
            size_t        _top{ 0 };

            RecastTileCacheLinearAllocator()
                : _buffer{}
            {
                _buffer.resize( RecastTileCacheInternal::kBuildScratchBytes ); // 중괄호로 크기를 주면 원소 하나짜리 목록이 된다
            }

            void reset() override { _top = 0; }

            void* alloc( const size_t size ) override
            {
                const size_t aligned = ( size + RecastTileCacheInternal::kAllocationAlignmentMask ) & ~static_cast<size_t>( RecastTileCacheInternal::kAllocationAlignmentMask );
                if ( _top + aligned > _buffer.size() )
                    return nullptr;
                void* const pResult = _buffer.data() + _top;
                _top += aligned;
                return pResult;
            }

            void free( void* /*pPointer*/ ) override {} // 선형 — `reset` 이 한꺼번에 돌려준다
        };

        /** @brief 층에서 지은 폴리곤의 표시 비트와 그 타일의 오프 메시 링크를 채웁니다(정적 베이크와 같은 규칙 — `RecastUtil`). */
        struct RecastTileCacheMeshProcess final : public dtTileCacheMeshProcess
        {
            const vector<NavTileData>* _pListPack{ nullptr };
            const NavTileGrid*         _pGrid{ nullptr };
            RecastLinkArrays           _links; ///< 짓기 인자가 가리키는 배열이라 `process` 뒤에도 살아 있어야 한다

            void process( dtNavMeshCreateParams* pParams, uint8* pPolyAreas, uint16* pPolyFlags ) override
            {
                RecastUtil::applyPolyFlags( pPolyAreas, pPolyFlags, pParams->polyCount );
                // 링크는 그 타일의 첫 층에만 싣는다 — 층마다 실으면 같은 링크가 겹친다. 끝은 이웃 타일이 끼워질 때 연결된다.
                // 층을 짓는 타일은 `installPack` 이 격자 안인지 본 자리다. 빈 칸은 바이트가 없어 `parsePack` 이 거절한다.
                RecastTileCacheInternal::ParsedPack parsed;
                const bool                          bLinksHere = pParams->tileLayer == 0 && RecastTileCacheInternal::parsePack( ( *_pListPack )[_pGrid->getTileIndex( pParams->tileX, pParams->tileY )], parsed );
                if ( bLinksHere == false )
                    parsed._listLink.clear(); // 읽다 만 팩이 반쯤 채웠을 수 있다
                _links.assign( parsed._listLink );
                _links.applyTo( *pParams );
            }
        };
    } // namespace

    /** @brief 캐시가 빌려 쓰는 라이브러리 쪽 부품입니다(캐시보다 오래 살아야 한다 — 캐시를 먼저 놓는다). */
    struct RecastTileCache::Parts
    {
        RecastTileCacheLinearAllocator _allocator;
        RecastTileCacheNullCompressor  _compressor;
        RecastTileCacheMeshProcess     _meshProcess;
        uint32                         _pendingRequestCount{ 0 }; ///< 다음 `update` 가 처리할 장애물 요청 수
        bool                           _bUpToDate{ true };        ///< 지난 `update` 가 할 일을 다 끝냈다
    };

    RecastTileCache::RecastTileCache()
        : _pParts{ make_unique<Parts>() }
        , _pTileCache{ nullptr }
        , _listPack{}
        , _grid{}
    {
        _pParts->_meshProcess._pListPack = &_listPack;
        _pParts->_meshProcess._pGrid     = &_grid;
    }

    RecastTileCache::~RecastTileCache()
    {
        shutdown();
    }

    bool RecastTileCache::initialize( const NavAgentTypeDef& agentType, const NavTileGrid& grid, float32 minY )
    {
        shutdown();
        _grid = grid;
        _listPack.resize( static_cast<size_t>( grid.getTileCount() ) );
        dtTileCacheParams params{};
        params.orig[0]                = grid._origin._x;
        params.orig[1]                = minY;
        params.orig[2]                = grid._origin._z;
        params.cs                     = agentType._cellSize;
        params.ch                     = agentType._cellHeight;
        params.width                  = static_cast<int32>( agentType._tileSize );
        params.height                 = static_cast<int32>( agentType._tileSize );
        params.walkableHeight         = agentType._height;
        params.walkableRadius         = agentType._radius;
        params.walkableClimb          = agentType._maxClimb;
        params.maxSimplificationError = agentType._maxEdgeError;
        params.maxTiles               = grid.getTileCount() * static_cast<int32>( NavigationConstant::kMaxCacheLayerCount );
        params.maxObstacles           = static_cast<int32>( agentType._maxCacheObstacleCount );
        _pTileCache                   = dtAllocTileCache();
        if ( _pTileCache == nullptr ||
             dtStatusFailed( _pTileCache->init( &params, &_pParts->_allocator, &_pParts->_compressor, &_pParts->_meshProcess ) ) )
        {
            SW_LOG_ERROR_ID( "RecastTileCache.NavmeshTileCacheCould", "Navmesh '%#' tile cache could not be initialized (%# tiles x %# layers, %# obstacles)", agentType._name.c_str(), grid.getTileCount(),
                             NavigationConstant::kMaxCacheLayerCount, agentType._maxCacheObstacleCount );
            shutdown();
            return false;
        }
        return true;
    }

    void RecastTileCache::shutdown()
    {
        dtFreeTileCache( _pTileCache );
        _pTileCache = nullptr;
        _listPack.clear();
        _pParts->_pendingRequestCount = 0;
        _pParts->_bUpToDate           = true;
    }

    bool RecastTileCache::tryMakeLayerPack( rcContext& context, rcCompactHeightfield& compact, const rcConfig& config, int32 tileX, int32 tileZ,
                                            const vector<NavOffMeshLink>& listLink, vector<uint8>& outBytes )
    {
        using Internal = RecastTileCacheInternal;
        outBytes.clear();
        rcHeightfieldLayerSet* pLayerSet = rcAllocHeightfieldLayerSet();
        if ( pLayerSet == nullptr )
            return false;
        if ( rcBuildHeightfieldLayers( &context, compact, config.borderSize, config.walkableHeight, *pLayerSet ) == false )
        {
            rcFreeHeightfieldLayerSet( pLayerSet );
            return false;
        }
        const int32 layerCount = MathUtil::min( pLayerSet->nlayers, static_cast<int32>( NavigationConstant::kMaxCacheLayerCount ) );
        if ( pLayerSet->nlayers > static_cast<int32>( NavigationConstant::kMaxCacheLayerCount ) )
            SW_LOG_WARNING_ID( "RecastTileCache.NavTileHeightLayers", "Nav tile (%#, %#) has %# height layers - only the lowest %# are kept", tileX, tileZ, pLayerSet->nlayers, NavigationConstant::kMaxCacheLayerCount );
        if ( layerCount == 0 )
        {
            rcFreeHeightfieldLayerSet( pLayerSet );
            return true;
        }

        RecastTileCacheNullCompressor compressor;
        Internal::kPackFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writePod( static_cast<uint32>( layerCount ) );
        bool bBuilt = true;
        for ( int32 layerIndex = 0; layerIndex < layerCount && bBuilt; ++layerIndex )
        {
            const rcHeightfieldLayer& layer = pLayerSet->layers[layerIndex];
            if ( Internal::isWithinLayerHeader( layer ) == false )
            {
                SW_LOG_ERROR_ID( "RecastTileCache.LayerTooWide", "Nav tile (%#, %#) layer is %# x %# cells - a tile cache layer holds at most %# per side; lower the tile size", tileX, tileZ, layer.width,
                                 layer.height, Internal::kMaxLayerCellCoord );
                bBuilt = false;
                break;
            }
            dtTileCacheLayerHeader header{};
            header.magic   = DT_TILECACHE_MAGIC;
            header.version = DT_TILECACHE_VERSION;
            header.tx      = tileX;
            header.ty      = tileZ;
            header.tlayer  = layerIndex;
            rcVcopy( header.bmin, layer.bmin );
            rcVcopy( header.bmax, layer.bmax );
            header.width  = static_cast<uint8>( layer.width );
            header.height = static_cast<uint8>( layer.height );
            header.minx   = static_cast<uint8>( layer.minx );
            header.maxx   = static_cast<uint8>( layer.maxx );
            header.miny   = static_cast<uint8>( layer.miny );
            header.maxy   = static_cast<uint8>( layer.maxy );
            header.hmin   = static_cast<uint16>( layer.hmin );
            header.hmax   = static_cast<uint16>( layer.hmax );
            uint8* pData{ nullptr };
            int32  dataSize{ 0 };
            if ( dtStatusFailed( dtBuildTileCacheLayer( &compressor, &header, layer.heights, layer.areas, layer.cons, &pData, &dataSize ) ) )
            {
                bBuilt = false;
                break;
            }
            writer.writePod( static_cast<uint32>( dataSize ) );
            writer.writeBytes( pData, static_cast<size_t>( dataSize ) );
            dtFree( pData );
        }
        rcFreeHeightfieldLayerSet( pLayerSet );
        if ( bBuilt == false )
        {
            outBytes.clear();
            return false;
        }
        writer.writePod( static_cast<uint32>( listLink.size() ) );
        for ( const NavOffMeshLink& link : listLink )
        {
            writer.writePod( link._start );
            writer.writePod( link._end );
            writer.writePod( link._radius );
            writer.writePod( link._userID );
            writer.writePod( link._area );
            writer.writePod( link._bBidirectional );
        }
        return true;
    }

    bool RecastTileCache::installPack( const NavTileData& pack, dtNavMesh& navMesh )
    {
        using Internal = RecastTileCacheInternal;
        if ( _pTileCache == nullptr || _grid.containsTile( pack._tileX, pack._tileZ ) == false )
            return false;
        Internal::ParsedPack parsed;
        if ( pack._bytes.empty() == false && Internal::parsePack( pack, parsed ) == false )
        {
            SW_LOG_ERROR_ID( "RecastTileCache.NavTileBytesNot", "Nav tile (%#, %#) bytes are not a tile-cache layer pack - the cooked navmesh does not match the obstacle mode", pack._tileX, pack._tileZ );
            return false;
        }
        // 층 하나가 거절되면 앞 층은 이미 캐시에 들어갔다. 옛 묶음(없으면 빈 묶음)으로 다시 끼워 그 자리를 부르기 전 모양으로 되돌린다.
        NavTileData oldPack{};
        oldPack._tileX = pack._tileX;
        oldPack._tileZ = pack._tileZ;
        oldPack._bytes = _listPack[_grid.getTileIndex( pack._tileX, pack._tileZ )]._bytes;
        if ( replacePackAt( pack, navMesh ) )
            return true;
        if ( replacePackAt( oldPack, navMesh ) == false )
            SW_LOG_ERROR_ID( "RecastTileCache.OldPackNotRestored", "Nav tile (%#, %#) could not be rebuilt from its old layer pack - that area has no navmesh", pack._tileX, pack._tileZ );
        return false;
    }

    bool RecastTileCache::replacePackAt( const NavTileData& pack, dtNavMesh& navMesh )
    {
        using Internal = RecastTileCacheInternal;
        Internal::ParsedPack parsed;
        if ( pack._bytes.empty() == false && Internal::parsePack( pack, parsed ) == false )
            return false; // `installPack` 이 읽어 본 바이트 · 끼워 둔 묶음이라 닿지 않는다

        // 옛것을 뺀다 — 압축 층, 그 자리의 모든 층의 내비메시 타일, 묶음.
        dtCompressedTileRef arrOldLayer[kTileQueryCapacity];
        const int32         oldLayerCount = _pTileCache->getTilesAt( pack._tileX, pack._tileZ, arrOldLayer, static_cast<int32>( kTileQueryCapacity ) );
        for ( int32 index = 0; index < oldLayerCount; ++index )
        {
            (void)_pTileCache->removeTile( arrOldLayer[index], nullptr, nullptr ); // 캐시가 들고 있던 데이터를 캐시가 놓는다
        }
        const dtNavMesh* const pConstNavMesh = &navMesh;
        const dtMeshTile*      arrOldTile[kTileQueryCapacity];
        const int32            oldTileCount = pConstNavMesh->getTilesAt( pack._tileX, pack._tileZ, arrOldTile, static_cast<int32>( kTileQueryCapacity ) );
        for ( int32 index = 0; index < oldTileCount; ++index )
        {
            (void)navMesh.removeTile( pConstNavMesh->getTileRef( arrOldTile[index] ), nullptr, nullptr ); // 방금 찾은 타일의 참조라 실패하지 않는다
        }
        NavTileData& slot = _listPack[_grid.getTileIndex( pack._tileX, pack._tileZ )];
        slot              = NavTileData{};
        if ( pack._bytes.empty() )
            return true;

        // 새 층을 캐시에 넣는다(캐시가 복사본을 갖고 놓는다).
        for ( size_t layerIndex = 0; layerIndex < parsed._listLayer.size(); ++layerIndex )
        {
            const int32  layerSize = parsed._listLayerSize[layerIndex];
            uint8* const pData     = static_cast<uint8*>( dtAlloc( static_cast<size_t>( layerSize ), DT_ALLOC_PERM ) );
            if ( pData == nullptr )
                return false;
            Memory::copy( pData, parsed._listLayer[layerIndex], static_cast<size_t>( layerSize ) );
            if ( dtStatusFailed( _pTileCache->addTile( pData, layerSize, DT_COMPRESSEDTILE_FREE_DATA, nullptr ) ) )
            {
                dtFree( pData );
                SW_LOG_ERROR_ID( "RecastTileCache.NavTileLayerRejected", "Nav tile (%#, %#) layer %# was rejected by the tile cache (full or not this layout)", pack._tileX, pack._tileZ, layerIndex );
                return false;
            }
        }
        // 메시 처리기가 짓는 동안 이 묶음에서 링크를 찾는다 — 층이 다 들어간 뒤 짓기 전에 적는다.
        slot = pack;
        // 지금 든 장애물로 이 타일의 층마다 내비메시 타일을 짓는다.
        if ( dtStatusFailed( _pTileCache->buildNavMeshTilesAt( pack._tileX, pack._tileZ, &navMesh ) ) )
        {
            SW_LOG_ERROR_ID( "RecastTileCache.NavTileBuildFailed", "Nav tile (%#, %#) could not be built from its layers (navmesh full or out of build memory)", pack._tileX, pack._tileZ );
            return false;
        }
        return true;
    }

    void RecastTileCache::collectPacks( vector<NavTileData>& outListPack ) const
    {
        outListPack.clear();
        for ( const NavTileData& pack : _listPack )
        {
            if ( pack._bytes.empty() == false )
                outListPack.push_back( pack );
        }
    }

    NavObstacleRef RecastTileCache::addObstacle( const NavCacheObstacleDesc& desc )
    {
        if ( _pTileCache == nullptr )
            return 0;
        // Detour 가 쓸 모양을 먼저 채워 그 경계 상자(Detour 식 그대로)가 걸치는 타일 층을 센다.
        dtTileCacheObstacle probe{};
        if ( desc._bCylinder )
        {
            // Detour 원기둥의 자리는 바닥 가운데다.
            probe.type            = DT_OBSTACLE_CYLINDER;
            probe.cylinder.pos[0] = desc._center._x;
            probe.cylinder.pos[1] = desc._center._y - desc._halfExtents._y;
            probe.cylinder.pos[2] = desc._center._z;
            probe.cylinder.radius = desc._halfExtents._x;
            probe.cylinder.height = desc._halfExtents._y * 2.0f;
        }
        else
        {
            probe.type                       = DT_OBSTACLE_ORIENTED_BOX;
            probe.orientedBox.center[0]      = desc._center._x;
            probe.orientedBox.center[1]      = desc._center._y;
            probe.orientedBox.center[2]      = desc._center._z;
            probe.orientedBox.halfExtents[0] = desc._halfExtents._x;
            probe.orientedBox.halfExtents[1] = desc._halfExtents._y;
            probe.orientedBox.halfExtents[2] = desc._halfExtents._z;
        }
        // Detour 는 장애물 하나가 고칠 타일 층을 DT_MAX_TOUCHED_TILES 개에서 말없이 자른다 — 넘으면 일부 타일에만 구멍이 난다. 자르지 않고 거절한다.
        float32 arrBoundsMin[3]{};
        float32 arrBoundsMax[3]{};
        _pTileCache->getObstacleBounds( &probe, arrBoundsMin, arrBoundsMax );
        dtCompressedTileRef arrTouched[DT_MAX_TOUCHED_TILES + 1]{};
        int32               touchedCount{ 0 };
        _pTileCache->queryTiles( arrBoundsMin, arrBoundsMax, arrTouched, &touchedCount, DT_MAX_TOUCHED_TILES + 1 );
        if ( touchedCount > DT_MAX_TOUCHED_TILES )
        {
            SW_LOG_ERROR_ID( "RecastTileCache.NavObstacleBoundsX", "Nav obstacle bounds (%# x %# m) touch more than %# tile layers - split the obstacle or raise _tileSize", arrBoundsMax[0] - arrBoundsMin[0],
                             arrBoundsMax[2] - arrBoundsMin[2], DT_MAX_TOUCHED_TILES );
            return 0;
        }
        dtObstacleRef  ref{ 0 };
        const dtStatus status = desc._bCylinder ? _pTileCache->addObstacle( probe.cylinder.pos, probe.cylinder.radius, probe.cylinder.height, &ref )
                                                : _pTileCache->addBoxObstacle( probe.orientedBox.center, probe.orientedBox.halfExtents, desc._yaw, &ref );
        if ( dtStatusFailed( status ) )
        {
            SW_LOG_ERROR_ID( "RecastTileCache.NavObstacleCouldNot", "Nav obstacle could not enter the tile cache (cache full or too many requests this frame) - raise _maxCacheObstacleCount" );
            return 0;
        }
        ++_pParts->_pendingRequestCount;
        return static_cast<NavObstacleRef>( ref );
    }

    void RecastTileCache::removeObstacle( NavObstacleRef obstacle )
    {
        if ( _pTileCache == nullptr || obstacle == 0 )
            return;
        if ( dtStatusFailed( _pTileCache->removeObstacle( static_cast<dtObstacleRef>( obstacle ) ) ) )
        {
            SW_LOG_ERROR_ID( "RecastTileCache.NavObstacleCouldNot2", "Nav obstacle %# could not leave the tile cache (too many requests this frame)", obstacle );
            return;
        }
        ++_pParts->_pendingRequestCount;
    }

    bool RecastTileCache::update( float32 deltaSeconds, dtNavMesh& navMesh )
    {
        if ( _pTileCache == nullptr )
            return false;
        const bool bHadJobs = _pParts->_pendingRequestCount > 0 || _pParts->_bUpToDate == false;
        if ( bHadJobs == false )
            return false;
        bool           bUpToDate = false;
        const dtStatus status    = _pTileCache->update( deltaSeconds, &navMesh, &bUpToDate );
        if ( dtStatusFailed( status ) )
            SW_LOG_ERROR_ID( "RecastTileCache.NavTileCacheUpdate", "Nav tile cache update failed (status 0x%#)", static_cast<uint32>( status ) );
        _pParts->_pendingRequestCount = 0;
        _pParts->_bUpToDate           = bUpToDate;
        return true;
    }
} // namespace sw
