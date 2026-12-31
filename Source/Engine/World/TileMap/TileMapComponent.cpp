#include "pch.h"

#include "Engine/World/TileMap/TileMapComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Spatial/GridTopology.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Visual/2D/SpriteInstanceBatch.h"
#include "Engine/Rendering/Visual/2D/SpriteRenderUtil.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/TileMap/TileMapData.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kTileMapStateFormat{ "TMAP" };

        /** @brief 칠한 칸 하나의 상태입니다. */
        struct PaintedCell
        {
            uint32        _index{ 0 };
            hashed_string _brush{}; ///< 빈 이름이면 지운 칸
        };

        /** @brief 만든 청크 배치마다 @p func 를 부릅니다(빈 청크는 nullptr 라 건너뛴다). */
        template <typename TFunc>
        void forEachBatch( vector<unique_ptr<SpriteInstanceBatch>>& listBatch, TFunc&& func )
        {
            for ( unique_ptr<SpriteInstanceBatch>& pBatch : listBatch )
            {
                if ( pBatch != nullptr )
                    func( *pBatch );
            }
        }
    } // namespace

    TileMapComponent::TileMapComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _bGenerateColliders{ SW_TRUE }
        , _bLoaded{ SW_FALSE }
        , _bChunkBuildQueued{ SW_FALSE }
        , _map{}
        , _pTileSet{}
        , _chunkGrid{}
        , _lastOwnerVersion{ constant::InvalidIndex::kUint32 }
        , _listPaintedFlag{}
        , _listBrushIndex{}
        , _listAnimatedFlag{}
        , _listAnimatedCell{}
        , _collision{}
        , _listChunkBatch{}
        , _lastOwnerWorld{ float4x4::Identity }
        , _tileSetReload{}
        , _animationElapsed{}
    {
    }

    TileMapComponent::~TileMapComponent()
    {
        releaseChunks();
    }

    void TileMapComponent::onUnregister( GameObjectManager& manager )
    {
        removePhysicsBodies();
        releaseChunks();
        SceneComponent::onUnregister( manager );
    }

    void TileMapComponent::onPostLoad()
    {
        SceneComponent::onPostLoad();
        // 편집 중 미리보기 — 플레이 전에도 보이게 그리기 배치만 만든다(바디는 플레이 시작의 rebuild 가 만든다).
        if ( _tileMapPath.empty() == false && loadTileMap() )
            (void)rebuildChunks(); // 관리자가 없으면(소유자 없음) 그릴 곳이 없다 — 알릴 것도 없다
    }

    void TileMapComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        const bool bLoadFailed = _bLoaded == SW_FALSE && _tileMapPath.empty() == false && loadTileMap() == false;
        if ( bLoadFailed )
            return;
        if ( _bLoaded == SW_TRUE )
            (void)rebuild(); // 관리자가 없으면(소유자 없음) 그릴 곳이 없다 — 알릴 것도 없다
    }

    void TileMapComponent::onEndPlay()
    {
        removePhysicsBodies();
        SceneComponent::onEndPlay();
    }

    void TileMapComponent::onTick( TickContext& context )
    {
        // 타일셋을 다시 읽었으면(핫 리로드 — 떼어 낸 새 객체) 칠한 맵은 그대로 두고 새 타일셋으로 번호 · 배치를 다시 짓는다.
        if ( _pTileSet != nullptr && _tileSetReload.takeChanged() )
        {
            shared_ptr<const TileSetAsset> pReloaded = SharedAssetCache<TileSetAsset>::load( _map._tileSetPath ).snapshot();
            if ( pReloaded != nullptr && pReloaded != _pTileSet )
            {
                const TileMapData map         = _map;
                vector<uint8>     listPainted = std::move( _listPaintedFlag );
                setTileMapData( map, std::move( pReloaded ) );
                _listPaintedFlag = std::move( listPainted ); // 같은 맵에 타일셋만 바뀌었다 — 칠한 칸은 그대로다
                // 청크 배치를 다시 만드는 것은 씬 레지스트리 쓰기라 틱 뒤(같은 프레임)에 한다.
                if ( _bLoaded == SW_TRUE )
                {
                    context.deferPostTickOnComponent( *this, []( TileMapComponent& tiles )
                    { (void)tiles.rebuild(); } );
                }
            }
        }
        // 이번 틱까지 칠한 칸의 청크 바디를 한 번에(칸마다 맵 전체를 다시 만들지 않는다). 바디를 고치는 것은 씬 쓰기라 틱 뒤(같은 프레임)에 한다.
        if ( _collision.isDirty() )
        {
            context.deferPostTickOnComponent( *this, []( TileMapComponent& tiles )
            { tiles.flushCollision(); } );
        }
        // 오브젝트가 움직였는지 본다. 타일맵은 대개 서 있다 — 장면 컴포넌트와 월드 변경 번호가 그대로면 행렬도 읽지 않는다.
        // 번호가 바뀌어도 행렬이 같으면(같은 값으로 다시 합성) 칸을 다시 놓지 않도록 행렬 비교는 남긴다.
        const uint32 version        = getWorldTransformVersion();
        const bool   bSameTransform = version == _lastOwnerVersion; // 처음 틱은 번호가 무효 값이라 행렬을 읽는다
        _lastOwnerVersion           = version;
        const float4x4 ownerWorld   = bSameTransform ? _lastOwnerWorld : getWorldMatrix();
        const bool     bOwnerMoved  = bSameTransform == false && Memory::compare( &ownerWorld, &_lastOwnerWorld, sizeof( ownerWorld ) ) != 0;
        if ( bOwnerMoved )
        {
            _lastOwnerWorld = ownerWorld;
            // 충돌은 그리기 배치와 따로 오너를 따른다(그림 없는 서버에서도 만들 때의 월드 자리에 남지 않게).
            // 물리 바디를 옮기는 것은 씬 쓰기라 틱 뒤(같은 프레임)에 한다.
            context.deferPostTickOnComponent( *this, []( TileMapComponent& tiles )
            { tiles.followOwnerTransform(); } );
        }
        if ( _listChunkBatch.empty() )
            return;
        _animationElapsed += Duration::fromSeconds( context.getDeltaTime().count() );
        if ( bOwnerMoved )
        {
            for ( int32 chunkIndex = 0; chunkIndex < _chunkGrid.getChunkCount(); ++chunkIndex )
            {
                refreshChunkCells( chunkIndex );
            }
            return;
        }
        for ( const uint32 cellIndex : _listAnimatedCell )
        {
            refreshCellEntry( static_cast<int32>( cellIndex % static_cast<uint32>( _map._width ) ), static_cast<int32>( cellIndex / static_cast<uint32>( _map._width ) ) );
        }
    }

    bool TileMapComponent::loadTileMap()
    {
        // 맵 · 타일셋은 공유 캐시의 한 벌이다 — 씬의 미리 읽기가 읽어 둔 것을 받고, 같은 것을 쓰는 맵이 파일을 다시 읽지 않는다.
        const shared_ptr<const TileMapData> pMap = _tileMapPath.load().snapshot();
        if ( pMap == nullptr )
            return false;
        if ( pMap->_tileSetPath.empty() )
        {
            SW_LOG_ERROR_ID( "TileMap.TileMapNoTile", "Tile map '%#' has no tile layer (<tileLayer tileSet=...>)", _tileMapPath.c_str() );
            return false;
        }
        _tileSetReload.markSeen();
        shared_ptr<const TileSetAsset> pTileSet = SharedAssetCache<TileSetAsset>::load( pMap->_tileSetPath ).snapshot();
        if ( pTileSet == nullptr )
            return false;
        setTileMapData( *pMap, std::move( pTileSet ) );
        return _bLoaded == SW_TRUE;
    }

    const TileSetAsset& TileMapComponent::getTileSet() const
    {
        // 읽기 전의 상태는 빈 타일셋으로 읽는다 — 값을 지어내는 대체가 아니라 "그릴 브러시 없음" 이다.
        static const TileSetAsset s_noTileSet{};
        return _pTileSet != nullptr ? *_pTileSet : s_noTileSet;
    }

    void TileMapComponent::setTileMapData( const TileMapData& map, shared_ptr<const TileSetAsset> pTileSet )
    {
        // 받은 타일셋이 지금 판이다 — 넘겨받는 입구마다 다시 읽기 횟수를 맞춘다. 맵 파일 길(`loadTileMap`)만 적으면 타일셋을 직접 넘긴 쪽(편집기 · 테스트)은
        // 그 전의 다시 읽기를 낡음으로 보고 첫 틱에 경로로 다시 받으려 한다(글로 만든 타일셋은 경로가 없어 실패).
        _tileSetReload.markSeen();
        _map      = map;
        _pTileSet = std::move( pTileSet );
        _bLoaded  = SW_FALSE;
        if ( _pTileSet == nullptr )
            return;
        const size_t count = static_cast<size_t>( _map._width ) * static_cast<size_t>( _map._height );
        if ( count == 0 || count > kMaxCellCount )
        {
            SW_LOG_ERROR_ID( "TileMap.TileMapCellsTile", "Tile map '%#' has %# cells - a tile layer holds 1..%#", _map._name, static_cast<uint32>( count ), static_cast<uint32>( kMaxCellCount ) );
            return;
        }
        // 팔레트의 이름은 타일셋에 있어야 한다 — 모르는 이름은 데이터 오류다(그 칸은 비운다).
        if ( _map.mapTileCells( getTileSet(), _listBrushIndex ) == false )
            SW_LOG_ERROR_ID( "TileMap.TileMapPaintsBrush", "Tile map '%#' paints a brush that tile set '%#' does not have - those cells are empty", _map._name, _map._tileSetPath );
        _chunkGrid = TileChunkGrid::make( _map._width, _map._height, kChunkSize );
        _listAnimatedFlag.assign( count, 0 );
        _listPaintedFlag.assign( count, SW_FALSE );
        _listAnimatedCell.clear();
        _bLoaded = SW_TRUE;
    }

    void TileMapComponent::onPropertyChanged( PropertyName propertyName )
    {
        SceneComponent::onPropertyChanged( propertyName );
        // 켜고 끄기를 빌더가 다시 보게 — 다른 칸은 다음 rebuild 가 맞춘다.
        if ( propertyName == getActivePropertyName() )
        {
            markAllChunksDirty();
            return;
        }
        // 패스 · 레이어 값은 지금 배치에 다시 싣는다(배치가 값이 바뀐 항목을 더티로 표시한다). 다시 짓지 않는다.
        if ( propertyName == SW_PROPERTY_NAME( TileMapComponent, _renderFlags ) )
        {
            forEachBatch( _listChunkBatch, [this]( SpriteInstanceBatch& batch )
            { batch.setOwnerComponent( this, _renderFlags ); } );
            return;
        }
        // 편집 중 미리보기 — 맵이 바뀌면 다시 읽고, 머티리얼 · 정렬이 바뀌면 배치를 다시 만든다.
        if ( propertyName == SW_PROPERTY_NAME( TileMapComponent, _tileMapPath ) )
        {
            _bLoaded = SW_FALSE;
            if ( _tileMapPath.empty() == false && loadTileMap() )
                (void)rebuildChunks(); // 관리자가 없으면 그릴 곳이 없다
            else
                releaseChunks();
            return;
        }
        const bool bLooksChanged = propertyName == SW_PROPERTY_NAME( TileMapComponent, _materialPath ) || propertyName == SW_PROPERTY_NAME( TileMapComponent, _sortingLayer ) || propertyName == SW_PROPERTY_NAME( TileMapComponent, _orderInLayer );
        if ( bLooksChanged && _bLoaded == SW_TRUE )
            (void)rebuildChunks(); // 관리자가 없으면 그릴 곳이 없다
    }

    void TileMapComponent::onOwnerActiveInHierarchyChanged()
    {
        SceneComponent::onOwnerActiveInHierarchyChanged();
        markAllChunksDirty();
    }

    void TileMapComponent::markAllChunksDirty()
    {
        forEachBatch( _listChunkBatch, []( SpriteInstanceBatch& batch )
        { batch.markAllEntriesDirty(); } );
    }

    bool TileMapComponent::rebuild()
    {
        if ( _bLoaded == SW_FALSE )
            return false;
        // 충돌은 그리기 배치를 못 만들어도(그림 없는 서버 · 머티리얼 실패) 짓는다 — 그림 실패는 반환값으로 알린다.
        const bool bDrawn = rebuildChunks();
        refreshCollision();
        return bDrawn;
    }

    bool TileMapComponent::rebuildChunks()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr || _bLoaded == SW_FALSE )
            return false;
        releaseChunks();
        _listChunkBatch.resize( static_cast<size_t>( _chunkGrid.getChunkCount() ) );
        _lastOwnerWorld = getWorldMatrix();
        _listAnimatedCell.clear();
        _listAnimatedFlag.assign( _listBrushIndex.size(), 0 );
        if ( ensurePaintedChunkBatches() == false )
            return false;
        for ( int32 chunkIndex = 0; chunkIndex < _chunkGrid.getChunkCount(); ++chunkIndex )
        {
            refreshChunkCells( chunkIndex );
        }
        return true;
    }

    bool TileMapComponent::ensurePaintedChunkBatches()
    {
        // 칠한 칸이 있는 청크만 배치를 만든다(빈 청크는 항목을 들지 않는다).
        const GridTopology grid = _map.getTopology();
        for ( int32 y = 0; y < grid._height; ++y )
        {
            for ( int32 x = 0; x < grid._width; ++x )
            {
                if ( _listBrushIndex[grid.toOffset( x, y )] != 0 && ensureChunkBatch( _chunkGrid.computeChunkIndex( x, y ) ) == false )
                    return false;
            }
        }
        return true;
    }

    bool TileMapComponent::ensureChunkBatch( int32 chunkIndex )
    {
        if ( chunkIndex < 0 || static_cast<size_t>( chunkIndex ) >= _listChunkBatch.size() )
            return false;
        unique_ptr<SpriteInstanceBatch>& pBatch = _listChunkBatch[static_cast<size_t>( chunkIndex )];
        if ( pBatch != nullptr )
            return true;
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return false;
        const TileRect                  rect  = _chunkGrid.computeChunkRect( chunkIndex );
        const uint32                    count = static_cast<uint32>( rect._width * rect._height );
        unique_ptr<SpriteInstanceBatch> batch = make_unique<SpriteInstanceBatch>();
        batch->setSorting( _sortingLayer, _orderInLayer );
        batch->setOwnerComponent( this, _renderFlags );
        if ( batch->initialize( *pManager, getTileSet().getAtlasPath(), count, _materialPath.path(), getTileSet().getNormalAtlasPath() ) == false )
            return false;
        pBatch = std::move( batch );
        return true;
    }

    void TileMapComponent::releaseChunks()
    {
        // 레지스트리에서 한 번에 뺀다(청크마다 빼면 항목 목록을 청크 수만큼 접는다). 오너가 매니저에서 빠졌으면 배치마다 소멸자 경로가 뺀다.
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            SpriteInstanceBatch::shutdownAll( *pManager, _listChunkBatch );
        }
        else
        {
            forEachBatch( _listChunkBatch, []( SpriteInstanceBatch& batch )
            { batch.shutdown(); } );
        }
        _listChunkBatch.clear();
    }

    void TileMapComponent::refreshChunkCells( int32 chunkIndex )
    {
        if ( _listChunkBatch[static_cast<size_t>( chunkIndex )] == nullptr )
            return; // 빈 청크 — 놓을 칸이 없다
        const TileRect rect = _chunkGrid.computeChunkRect( chunkIndex );
        for ( int32 y = rect._y; y < rect._y + rect._height; ++y )
        {
            for ( int32 x = rect._x; x < rect._x + rect._width; ++x )
            {
                refreshCellEntry( x, y );
            }
        }
    }

    bool TileMapComponent::setTileBrush( int32 x, int32 y, string_view brushName )
    {
        const GridTopology     grid      = _map.getTopology();
        const optional<size_t> cellIndex = grid.findOffset( x, y );
        if ( _bLoaded == SW_FALSE || cellIndex.has_value() == false )
            return false;
        uint16 value = 0;
        if ( brushName.empty() == false )
        {
            const optional<uint32> brush = getTileSet().findBrush( hashed_string( brushName ) );
            if ( brush.has_value() == false )
            {
                SW_LOG_ERROR_ID( "TileMap.TileSetNoBrush", "Tile set '%#' has no brush '%#'", _map._tileSetPath, brushName );
                return false;
            }
            value = static_cast<uint16>( *brush + 1u );
        }
        (void)_map.setTileBrush( x, y, brushName ); // 칸 범위는 위에서 봤다
        _listBrushIndex[*cellIndex]  = value;
        _listPaintedFlag[*cellIndex] = SW_TRUE;
        if ( _listChunkBatch.empty() == false )
        {
            // 규칙 타일은 이웃을 보므로 칠한 칸과 이웃 여덟 칸을 다시 고른다.
            for ( int32 offsetY = -1; offsetY <= 1; ++offsetY )
            {
                for ( int32 offsetX = -1; offsetX <= 1; ++offsetX )
                {
                    if ( grid.isInside( x + offsetX, y + offsetY ) )
                        refreshCellEntry( x + offsetX, y + offsetY );
                }
            }
        }
        // 충돌은 그리기 배치와 따로 표시한다. 단단함은 그 칸의 브러시만 보므로 이웃 청크는 그대로다.
        _collision.setSolid( x, y, TileGridUtil::isSolidBrush( getTileSet(), value ) );
        return true;
    }

    void TileMapComponent::serializeState( StateIO& io )
    {
        vector<PaintedCell> listCell;
        if ( io.isWriting() )
        {
            const vector<TileBrush>& listBrush = getTileSet().getBrushes();
            for ( size_t index = 0; index < _listPaintedFlag.size(); ++index )
            {
                if ( _listPaintedFlag[index] == SW_FALSE )
                    continue;
                const uint16 brush = _listBrushIndex[index];
                listCell.push_back( PaintedCell{ static_cast<uint32>( index ), brush > 0 ? listBrush[brush - 1u]._name : hashed_string{} } );
            }
            if ( listCell.empty() )
                return; // 칠하지 않은 맵은 파일에서 그대로 선다
        }
        io.header( kTileMapStateFormat );
        io.list( listCell, []( StateIO& entryIO, PaintedCell& cell )
        {
            entryIO.value( cell._index );
            entryIO.value( cell._brush );
        } );
        if ( io.isWriting() )
            return;
        io.end();
        // 맵이 줄었거나 브러시가 사라진 세이브는 통째로 거절한다 — 반쯤 칠한 맵을 남기지 않는다.
        for ( const PaintedCell& cell : listCell )
        {
            const bool bKnownCell = cell._index < _listPaintedFlag.size() && ( cell._brush.empty() || getTileSet().findBrush( cell._brush ).has_value() );
            if ( io.validate( bKnownCell ) == false )
                return;
        }
        if ( io.isOk() == false )
            return;
        for ( const PaintedCell& cell : listCell )
        {
            const uint32 width = static_cast<uint32>( _map._width );
            (void)setTileBrush( static_cast<int32>( cell._index % width ), static_cast<int32>( cell._index / width ), cell._brush.c_str() ); // 칸 · 브러시는 위에서 봤다
        }
    }

    void TileMapComponent::computeWorldOutline( vector<float4>& outListSegment, vector<float2>& outListOutward ) const
    {
        outListSegment.clear();
        outListOutward.clear();
        const float32  size  = getTileSet().getTileSize();
        const float4x4 world = getWorldMatrix();
        for ( const TileEdge& edge : _collision.getOutlineEdges() )
        {
            // 격자는 y 가 아래로, 월드는 위로 자란다.
            const float3 start = float3::transform( float3{ static_cast<float32>( edge._start._x ) * size, -static_cast<float32>( edge._start._y ) * size, 0.0f }, world );
            const float3 end   = float3::transform( float3{ static_cast<float32>( edge._end._x ) * size, -static_cast<float32>( edge._end._y ) * size, 0.0f }, world );
            outListSegment.push_back( float4{ start._x, start._y, end._x, end._y } );
            outListOutward.push_back( float2{ static_cast<float32>( edge._outward._x ), -static_cast<float32>( edge._outward._y ) } );
        }
    }

    void TileMapComponent::computeNavCosts( vector<uint8>& outListCost ) const
    {
        constexpr uint8 kEmptyCost = 10;
        TileGridUtil::makeNavCosts( getTileSet(), _listBrushIndex, kEmptyCost, outListCost );
    }

    void TileMapComponent::refreshCellEntry( int32 x, int32 y )
    {
        const int32                      chunkIndex = _chunkGrid.computeChunkIndex( x, y );
        unique_ptr<SpriteInstanceBatch>& pBatch     = _listChunkBatch[static_cast<size_t>( chunkIndex )];
        const uint32                     entry      = _chunkGrid.computeEntryIndex( x, y );
        const TileVisual*                pVisual    = getTileSet().resolveVisual( _listBrushIndex, _map._width, _map._height, x, y );
        const bool                       bVisible   = pVisual != nullptr && pVisual->_listFrameCell.empty() == false;
        if ( bVisible == false )
        {
            if ( pBatch != nullptr )
                pBatch->setEntryVisible( entry, false );
            return;
        }
        if ( pBatch == nullptr )
        {
            // 빈 청크에 칠했다. 배치를 만드는 것은 구조 변경이라 틱 중에는 틱 뒤로 미룬다(그 청크를 통째로 다시 놓는다).
            if ( _bChunkBuildQueued == SW_TRUE )
                return;
            const GameObjectManager* pManager = findManager();
            if ( pManager == nullptr )
                return;
            _bChunkBuildQueued = SW_TRUE;
            pManager->executeOrDeferPostTickOnComponent( *this, []( TileMapComponent& tiles )
            {
                tiles._bChunkBuildQueued = SW_FALSE;
                vector<uint8> listHadBatch( tiles._listChunkBatch.size() );
                for ( size_t index = 0; index < listHadBatch.size(); ++index )
                {
                    listHadBatch[index] = tiles._listChunkBatch[index] != nullptr;
                }
                (void)tiles.ensurePaintedChunkBatches(); // 만들지 못한 청크는 그리지 않는다 — 만든 청크만 아래에서 놓는다
                for ( size_t index = 0; index < listHadBatch.size(); ++index )
                {
                    if ( listHadBatch[index] == 0 && tiles._listChunkBatch[index] != nullptr )
                        tiles.refreshChunkCells( static_cast<int32>( index ) );
                }
            } );
            return;
        }
        const size_t cellIndex = _map.getTopology().toOffset( x, y );
        if ( pVisual->isAnimated() && _listAnimatedFlag[cellIndex] == 0 )
        {
            _listAnimatedFlag[cellIndex] = 1;
            _listAnimatedCell.push_back( static_cast<uint32>( cellIndex ) );
        }
        const float32  size = getTileSet().getTileSize();
        const float3   local{ ( static_cast<float32>( x ) + 0.5f ) * size, -( static_cast<float32>( y ) + 0.5f ) * size, 0.0f };
        const float4x4 world = SpriteInstanceBatch::makeQuadWorld( local, size, size ) * _lastOwnerWorld;
        const float4   uv    = getTileSet().computeCellUVRect( pVisual->computeCellAt( _animationElapsed ).value() ); // 읽은 타일셋의 모습은 셀이 있다(collectIssues)
        pBatch->setEntry( entry, world, uv, float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
    }

    void TileMapComponent::refreshCollision()
    {
        removePhysicsBodies(); // 다시 읽은 데이터(레이어 · 재질)로 새로 짓는다 — 칠한 칸의 셰이프만 가는 길과 나눈다
        vector<uint8> listSolid;
        TileGridUtil::makeSolidMask( getTileSet(), _listBrushIndex, listSolid );
        _collision.reset( _chunkGrid, getTileSet().getTileSize(), std::move( listSolid ) );
        flushCollision();
    }

    void TileMapComponent::flushCollision()
    {
        if ( _collision.isDirty() == false )
            return;
        // 타일 충돌은 씬의 2D 물리 씬의 정적 바디다(유니티 TilemapCollider2D) — 강체를 막고, 2D 콜라이더(센서)가 겹침으로 본다.
        GameObjectManager* pManager = findMutableManager();
        IPhysicsScene2D*   pScene   = nullptr;
        if ( _bGenerateColliders == SW_TRUE && pManager != nullptr )
            pScene = pManager->getSubsystem<sw::ScenePhysicsSubsystem>().getScene2D();
        else
            removePhysicsBodies();
        float2            scale{};
        PhysicsBodyDesc2D desc = makeColliderDesc( scale );
        _collision.flush( pScene, std::move( desc ), scale );
    }

    void TileMapComponent::followOwnerTransform()
    {
        GameObjectManager* pManager = findMutableManager();
        IPhysicsScene2D*   pScene   = pManager != nullptr ? pManager->getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D() : nullptr;
        if ( pScene == nullptr )
            return;
        float2            scale{};
        PhysicsBodyDesc2D desc = makeColliderDesc( scale );
        _collision.followOwner( *pScene, std::move( desc ), scale );
    }

    PhysicsBodyDesc2D TileMapComponent::makeColliderDesc( float2& outScale ) const
    {
        const float4x4    world  = getWorldMatrix();
        const float3      origin = float3::transform( float3{ 0.0f, 0.0f, 0.0f }, world );
        const float3      axisX  = float3::transform( float3{ 1.0f, 0.0f, 0.0f }, world ) - origin;
        const float3      axisY  = float3::transform( float3{ 0.0f, 1.0f, 0.0f }, world ) - origin;
        PhysicsBodyDesc2D desc;
        desc._position = float2{ origin._x, origin._y };
        desc._rotation = MathUtil::atan2( axisX._y, axisX._x );
        desc._type     = PhysicsBodyType::Static;
        desc._layer    = static_cast<uint8>( _colliderLayer );
        desc._material = _colliderMaterial;
        desc._userData = getOwner().getObjectID();
        // 거울(음수 배율)은 회전으로 담지 못한다 — Y 배율의 부호로 실어 셰이프 자리를 뒤집는다(Godot 은 변환 행렬째, 유니티는 셰이프를 다시 굽는다).
        const float32 handedness = axisX._x * axisY._y - axisX._y * axisY._x;
        const float32 lengthY    = MathUtil::sqrt( axisY._x * axisY._x + axisY._y * axisY._y );
        outScale                 = float2{ MathUtil::sqrt( axisX._x * axisX._x + axisX._y * axisX._y ), handedness < 0.0f ? -lengthY : lengthY };
        return desc;
    }

    void TileMapComponent::removePhysicsBodies()
    {
        GameObjectManager* pManager = findMutableManager();
        _collision.releaseBodies( pManager != nullptr ? pManager->getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D() : nullptr );
    }

    TileMapComponent::ChunkCollision::ChunkCollision()
        : _chunkGrid{}
        , _tileSize{ 0.0f }
        , _scale{ 1.0f, 1.0f }
        , _listSolid{}
        , _listSolidRect{}
        , _listOutlineEdge{}
        , _listChunkBody{}
        , _listChunkDirty{}
        , _bDirty{ SW_FALSE }
    {
    }

    void TileMapComponent::ChunkCollision::reset( const TileChunkGrid& chunkGrid, float32 tileSize, vector<uint8> listSolid )
    {
        SW_ASSERT( listSolid.size() == static_cast<size_t>( chunkGrid._map.getCellCount() ) );
        _chunkGrid = chunkGrid;
        _tileSize  = tileSize;
        _listSolid = std::move( listSolid );
        _listChunkDirty.assign( static_cast<size_t>( _chunkGrid.getChunkCount() ), SW_TRUE );
        _bDirty = SW_TRUE;
    }

    void TileMapComponent::ChunkCollision::setSolid( int32 x, int32 y, bool bSolid )
    {
        const optional<size_t> cellIndex = _chunkGrid._map.findOffset( x, y );
        if ( cellIndex.has_value() == false )
            return;
        _listSolid[*cellIndex]                                                       = bSolid ? SW_TRUE : SW_FALSE;
        _listChunkDirty[static_cast<size_t>( _chunkGrid.computeChunkIndex( x, y ) )] = SW_TRUE;
        _bDirty                                                                      = SW_TRUE;
    }

    void TileMapComponent::ChunkCollision::flush( IPhysicsScene2D* pScene, PhysicsBodyDesc2D bodyDesc, const float2& scale )
    {
        _bDirty = SW_FALSE;
        TileGridUtil::mergeSolidRectangles( _listSolid, _chunkGrid._map._width, _chunkGrid._map._height, _listSolidRect );
        TileGridUtil::traceSolidOutline( _listSolid, _chunkGrid._map._width, _chunkGrid._map._height, _listOutlineEdge );
        if ( pScene != nullptr )
            updateBodies( *pScene, bodyDesc, scale );
    }

    void TileMapComponent::ChunkCollision::followOwner( IPhysicsScene2D& scene, PhysicsBodyDesc2D bodyDesc, const float2& scale )
    {
        if ( _listChunkBody.empty() )
            return;
        updateBodies( scene, bodyDesc, scale );
        for ( const PhysicsBodyHandle& body : _listChunkBody )
        {
            if ( scene.isBodyValid( body ) )
                scene.setBodyTransform( body, bodyDesc._position, bodyDesc._rotation );
        }
    }

    void TileMapComponent::ChunkCollision::releaseBodies( IPhysicsScene2D* pScene )
    {
        if ( pScene != nullptr )
        {
            for ( const PhysicsBodyHandle& body : _listChunkBody )
            {
                if ( pScene->isBodyValid( body ) )
                    pScene->destroyBody( body );
            }
        }
        _listChunkBody.clear();
        _listChunkDirty.assign( _listChunkDirty.size(), SW_TRUE ); // 바디가 없으니 다음에 지을 때는 모든 청크다
    }

    void TileMapComponent::ChunkCollision::updateBodies( IPhysicsScene2D& scene, PhysicsBodyDesc2D& inoutDesc, const float2& scale )
    {
        // 배율은 모든 청크의 셰이프에 든다 — 칠한 청크만 새 배율로 짓고 배율을 적으면 나머지 청크는 옛 크기로 남는다.
        const bool bScaleChanged = MathUtil::abs( scale._x - _scale._x ) > MathUtil::kEpsilon || MathUtil::abs( scale._y - _scale._y ) > MathUtil::kEpsilon;
        if ( bScaleChanged )
        {
            _scale = scale;
            _listChunkDirty.assign( _listChunkDirty.size(), SW_TRUE );
        }
        _listChunkBody.resize( _listChunkDirty.size() );
        for ( int32 chunkIndex = 0; chunkIndex < _chunkGrid.getChunkCount(); ++chunkIndex )
        {
            uint8& bChunkDirty = _listChunkDirty[static_cast<size_t>( chunkIndex )];
            if ( bChunkDirty == SW_TRUE )
                updateChunkBody( chunkIndex, scene, inoutDesc );
            bChunkDirty = SW_FALSE;
        }
    }

    void TileMapComponent::ChunkCollision::updateChunkBody( int32 chunkIndex, IPhysicsScene2D& scene, PhysicsBodyDesc2D& inoutDesc )
    {
        PhysicsBodyHandle& body = _listChunkBody[static_cast<size_t>( chunkIndex )];
        makeChunkShapes( chunkIndex, inoutDesc._listShape );
        if ( scene.isBodyValid( body ) )
        {
            // 단단한 칸이 남으면 바디는 두고 셰이프만 간다 — 다시 만들면 이 청크에 닿아 있던 쌍마다 끝 → 시작이 난다(감사 S-4). 레이어 · 재질이 바뀌는
            // 전체 다시 짓기(`refreshCollision`)는 바디를 먼저 놓아 이 길에 오지 않는다.
            const bool bReshaped = inoutDesc._listShape.empty() == false &&
                                   scene.setBodyShape( body, span<const PhysicsShapeDesc2D>{ inoutDesc._listShape.data(), inoutDesc._listShape.size() }, inoutDesc._material, 0.0f );
            if ( bReshaped )
                return;
            scene.destroyBody( body );
        }
        body = inoutDesc._listShape.empty() ? PhysicsBodyHandle{} : scene.createBody( inoutDesc );
    }

    void TileMapComponent::ChunkCollision::makeChunkShapes( int32 chunkIndex, vector<PhysicsShapeDesc2D>& outListShape ) const
    {
        outListShape.clear();
        const TileRect     chunk = _chunkGrid.computeChunkRect( chunkIndex );
        const GridTopology chunkCells( chunk._width, chunk._height );
        vector<uint8>      listChunkSolid( static_cast<size_t>( chunkCells.getCellCount() ), 0u );
        for ( int32 y = 0; y < chunk._height; ++y )
        {
            for ( int32 x = 0; x < chunk._width; ++x )
            {
                listChunkSolid[chunkCells.toOffset( x, y )] = _listSolid[_chunkGrid._map.toOffset( chunk._x + x, chunk._y + y )];
            }
        }
        vector<TileRect> listRect;
        TileGridUtil::mergeSolidRectangles( listChunkSolid, chunk._width, chunk._height, listRect );
        for ( const TileRect& rect : listRect )
        {
            // 셰이프는 맵 원점(오브젝트 자리) 기준이다 — 칸 (x, y) 는 오른쪽 · 아래(-Y)로 간다. 바디는 배율을 갖지 않아 축 배율을 곱한다.
            PhysicsShapeDesc2D shape;
            shape._type          = PhysicsShapeType2D::Box;
            shape._halfExtents   = float2{ static_cast<float32>( rect._width ) * _tileSize * 0.5f * MathUtil::abs( _scale._x ),
                                           static_cast<float32>( rect._height ) * _tileSize * 0.5f * MathUtil::abs( _scale._y ) };
            shape._localPosition = float2{ ( static_cast<float32>( chunk._x + rect._x ) + static_cast<float32>( rect._width ) * 0.5f ) * _tileSize * _scale._x,
                                           -( static_cast<float32>( chunk._y + rect._y ) + static_cast<float32>( rect._height ) * 0.5f ) * _tileSize * _scale._y };
            outListShape.push_back( shape );
        }
    }

    SW_COMPONENT_STATE_CODEC( TileMapComponent )
} // namespace sw
