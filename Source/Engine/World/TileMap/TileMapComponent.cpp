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
        struct TileMapComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "TMAP" };

            /** @brief 칠한 칸 하나의 상태입니다. */
            struct PaintedCell
            {
                uint32        _index{ 0 };
                hashed_string _brush{}; ///< 빈 이름이면 지운 칸
            };

            /** @brief 만든 청크 배치마다 @p func 를 부릅니다(빈 청크는 nullptr 라 건너뛴다). */
            template <typename TFunc>
            static void forEachBatch( vector<unique_ptr<SpriteInstanceBatch>>& batches, TFunc&& func )
            {
                for ( unique_ptr<SpriteInstanceBatch>& pBatch : batches )
                {
                    if ( pBatch != nullptr )
                        func( *pBatch );
                }
            }
        };
    } // namespace

    TileMapComponent::TileMapComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _bGenerateColliders{ SW_TRUE }
        , _map{}
        , _pTileSet{}
        , _chunkGrid{}
        , _paintedFlags{}
        , _brushIndices{}
        , _animatedFlags{}
        , _animatedCells{}
        , _solidRects{}
        , _outlineEdges{}
        , _chunkBodies{}
        , _chunkDirtyList{}
        , _colliderScale{ 1.0f, 1.0f }
        , _chunkBatches{}
        , _lastOwnerWorld{ float4x4::Identity }
        , _lastOwnerVersion{ constant::invalid_index::kUint32 }
        , _tileSetReload{}
        , _animationElapsed{}
        , _bLoaded{ SW_FALSE }
        , _bChunkBuildQueued{ SW_FALSE }
        , _bCollisionDirty{ SW_FALSE }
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
            shared_ptr<const TileSetAsset> pReloaded = SharedAssetCache<TileSetAsset>::acquire( _map._tileSetPath ).snapshot();
            if ( pReloaded != nullptr && pReloaded != _pTileSet )
            {
                const TileMapData map         = _map;
                vector<uint8>     paintedList = std::move( _paintedFlags );
                setTileMapData( map, std::move( pReloaded ) );
                _paintedFlags = std::move( paintedList ); // 같은 맵에 타일셋만 바뀌었다 — 칠한 칸은 그대로다
                // 청크 배치를 다시 만드는 것은 씬 레지스트리 쓰기라 틱 뒤(같은 프레임)에 한다.
                if ( _bLoaded == SW_TRUE )
                {
                    context.deferPostTickOnComponent( *this, []( TileMapComponent& tiles )
                    { (void)tiles.rebuild(); } );
                }
            }
        }
        // 이번 틱까지 칠한 칸의 청크 바디를 한 번에(칸마다 맵 전체를 다시 만들지 않는다). 바디를 고치는 것은 씬 쓰기라 틱 뒤(같은 프레임)에 한다.
        if ( _bCollisionDirty == SW_TRUE )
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
        if ( _chunkBatches.empty() )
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
        for ( const uint32 cellIndex : _animatedCells )
        {
            refreshCellEntry( static_cast<int32>( cellIndex % static_cast<uint32>( _map._width ) ), static_cast<int32>( cellIndex / static_cast<uint32>( _map._width ) ) );
        }
    }

    bool TileMapComponent::loadTileMap()
    {
        TileMapData map;
        if ( map.load( AssetID{ _tileMapPath } ) == false )
            return false;
        if ( map._tileSetPath.empty() )
        {
            SW_LOG_ERROR_ID( "TileMap.TileMapNoTile", "Tile map '%#' has no tile layer (<tileLayer tileSet=...>)", _tileMapPath.c_str() );
            return false;
        }
        // 타일셋은 공유 캐시의 한 벌이다 — 같은 타일셋을 쓰는 맵이 파일을 다시 읽지 않는다.
        _tileSetReload.markSeen();
        shared_ptr<const TileSetAsset> pTileSet = SharedAssetCache<TileSetAsset>::acquire( map._tileSetPath ).snapshot();
        if ( pTileSet == nullptr )
            return false;
        setTileMapData( map, std::move( pTileSet ) );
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
        if ( _map.mapTileCells( getTileSet(), _brushIndices ) == false )
            SW_LOG_ERROR_ID( "TileMap.TileMapPaintsBrush", "Tile map '%#' paints a brush that tile set '%#' does not have - those cells are empty", _map._name, _map._tileSetPath );
        _chunkGrid = TileChunkGrid::make( _map._width, _map._height, kChunkSize );
        _animatedFlags.assign( count, 0 );
        _paintedFlags.assign( count, SW_FALSE );
        _animatedCells.clear();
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
            TileMapComponentInternal::forEachBatch( _chunkBatches, [this]( SpriteInstanceBatch& batch )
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
        TileMapComponentInternal::forEachBatch( _chunkBatches, []( SpriteInstanceBatch& batch )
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
        _chunkBatches.resize( static_cast<size_t>( _chunkGrid.getChunkCount() ) );
        _lastOwnerWorld = getWorldMatrix();
        _animatedCells.clear();
        _animatedFlags.assign( _brushIndices.size(), 0 );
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
                if ( _brushIndices[grid.toOffset( x, y )] != 0 && ensureChunkBatch( _chunkGrid.computeChunkIndex( x, y ) ) == false )
                    return false;
            }
        }
        return true;
    }

    bool TileMapComponent::ensureChunkBatch( int32 chunkIndex )
    {
        if ( chunkIndex < 0 || static_cast<size_t>( chunkIndex ) >= _chunkBatches.size() )
            return false;
        unique_ptr<SpriteInstanceBatch>& pBatch = _chunkBatches[static_cast<size_t>( chunkIndex )];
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
            SpriteInstanceBatch::shutdownAll( *pManager, _chunkBatches );
        }
        else
        {
            TileMapComponentInternal::forEachBatch( _chunkBatches, []( SpriteInstanceBatch& batch )
            { batch.shutdown(); } );
        }
        _chunkBatches.clear();
    }

    void TileMapComponent::refreshChunkCells( int32 chunkIndex )
    {
        if ( _chunkBatches[static_cast<size_t>( chunkIndex )] == nullptr )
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
        _brushIndices[*cellIndex] = value;
        _paintedFlags[*cellIndex] = SW_TRUE;
        if ( _chunkBatches.empty() == false )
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
        // 충돌은 그리기 배치와 따로 표시한다. 단단함은 그 칸의 브러시만 보므로 이웃 청크는 그대로다(바디를 아직 짓지 않았으면 표시는 아무것도 하지 않는다).
        markCollisionDirty( _chunkGrid.computeChunkIndex( x, y ) );
        return true;
    }

    void TileMapComponent::serializeState( StateIO& io )
    {
        using Internal = TileMapComponentInternal;
        vector<Internal::PaintedCell> cells;
        if ( io.isWriting() )
        {
            const vector<TileBrush>& brushes = getTileSet().getBrushes();
            for ( size_t index = 0; index < _paintedFlags.size(); ++index )
            {
                if ( _paintedFlags[index] == SW_FALSE )
                    continue;
                const uint16 brush = _brushIndices[index];
                cells.push_back( Internal::PaintedCell{ static_cast<uint32>( index ), brush > 0 ? brushes[brush - 1u]._name : hashed_string{} } );
            }
            if ( cells.empty() )
                return; // 칠하지 않은 맵은 파일에서 그대로 선다
        }
        io.header( Internal::kStateFormat );
        io.list( cells, []( StateIO& entryIO, Internal::PaintedCell& cell )
        {
            entryIO.value( cell._index );
            entryIO.value( cell._brush );
        } );
        if ( io.isWriting() )
            return;
        io.end();
        // 맵이 줄었거나 브러시가 사라진 세이브는 통째로 거절한다 — 반쯤 칠한 맵을 남기지 않는다.
        for ( const Internal::PaintedCell& cell : cells )
        {
            const bool bKnownCell = cell._index < _paintedFlags.size() && ( cell._brush.empty() || getTileSet().findBrush( cell._brush ).has_value() );
            if ( io.validate( bKnownCell ) == false )
                return;
        }
        if ( io.isOk() == false )
            return;
        for ( const Internal::PaintedCell& cell : cells )
        {
            const uint32 width = static_cast<uint32>( _map._width );
            (void)setTileBrush( static_cast<int32>( cell._index % width ), static_cast<int32>( cell._index / width ), cell._brush.c_str() ); // 칸 · 브러시는 위에서 봤다
        }
    }

    optional<int32> TileMapComponent::getDisplayedCell( int32 x, int32 y ) const
    {
        const TileVisual* pVisual = getTileSet().resolveVisual( _brushIndices, _map._width, _map._height, x, y );
        return ( pVisual != nullptr ) ? pVisual->computeCellAt( _animationElapsed ) : nullopt;
    }

    float3 TileMapComponent::computeCellCenter( int32 x, int32 y ) const
    {
        const float32 size = getTileSet().getTileSize();
        const float3  local{ ( static_cast<float32>( x ) + 0.5f ) * size, -( static_cast<float32>( y ) + 0.5f ) * size, 0.0f };
        return float3::transform( local, getWorldMatrix() );
    }

    void TileMapComponent::computeWorldOutline( vector<float4>& outSegments, vector<float2>& outOutwardList ) const
    {
        outSegments.clear();
        outOutwardList.clear();
        const float32  size  = getTileSet().getTileSize();
        const float4x4 world = getWorldMatrix();
        for ( const TileEdge& edge : _outlineEdges )
        {
            // 격자는 y 가 아래로, 월드는 위로 자란다.
            const float3 start = float3::transform( float3{ static_cast<float32>( edge._start._x ) * size, -static_cast<float32>( edge._start._y ) * size, 0.0f }, world );
            const float3 end   = float3::transform( float3{ static_cast<float32>( edge._end._x ) * size, -static_cast<float32>( edge._end._y ) * size, 0.0f }, world );
            outSegments.push_back( float4{ start._x, start._y, end._x, end._y } );
            outOutwardList.push_back( float2{ static_cast<float32>( edge._outward._x ), -static_cast<float32>( edge._outward._y ) } );
        }
    }

    void TileMapComponent::computeNavCosts( vector<uint8>& outCosts ) const
    {
        constexpr uint8 kEmptyCost = 10;
        TileGridUtil::makeNavCosts( getTileSet(), _brushIndices, kEmptyCost, outCosts );
    }

    void TileMapComponent::setSorting( const hashed_string& layerName, int32 orderInLayer )
    {
        _sortingLayer = layerName;
        _orderInLayer = orderInLayer;
        TileMapComponentInternal::forEachBatch( _chunkBatches, [this]( SpriteInstanceBatch& batch )
        { batch.setSorting( _sortingLayer, _orderInLayer ); } );
    }

    void TileMapComponent::refreshCellEntry( int32 x, int32 y )
    {
        const int32                      chunkIndex = _chunkGrid.computeChunkIndex( x, y );
        unique_ptr<SpriteInstanceBatch>& pBatch     = _chunkBatches[static_cast<size_t>( chunkIndex )];
        const uint32                     entry      = _chunkGrid.computeEntryIndex( x, y );
        const TileVisual*                pVisual    = getTileSet().resolveVisual( _brushIndices, _map._width, _map._height, x, y );
        const bool                       bVisible   = pVisual != nullptr && pVisual->_frameCells.empty() == false;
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
                vector<uint8> hadBatches( tiles._chunkBatches.size() );
                for ( size_t index = 0; index < hadBatches.size(); ++index )
                {
                    hadBatches[index] = tiles._chunkBatches[index] != nullptr;
                }
                (void)tiles.ensurePaintedChunkBatches(); // 만들지 못한 청크는 그리지 않는다 — 만든 청크만 아래에서 놓는다
                for ( size_t index = 0; index < hadBatches.size(); ++index )
                {
                    if ( hadBatches[index] == 0 && tiles._chunkBatches[index] != nullptr )
                        tiles.refreshChunkCells( static_cast<int32>( index ) );
                }
            } );
            return;
        }
        const size_t cellIndex = _map.getTopology().toOffset( x, y );
        if ( pVisual->isAnimated() && _animatedFlags[cellIndex] == 0 )
        {
            _animatedFlags[cellIndex] = 1;
            _animatedCells.push_back( static_cast<uint32>( cellIndex ) );
        }
        const float32  size = getTileSet().getTileSize();
        const float3   local{ ( static_cast<float32>( x ) + 0.5f ) * size, -( static_cast<float32>( y ) + 0.5f ) * size, 0.0f };
        const float4x4 world = SpriteInstanceBatch::makeQuadWorld( local, size, size ) * _lastOwnerWorld;
        const float4   uv    = getTileSet().computeCellUVRect( pVisual->computeCellAt( _animationElapsed ).value() ); // 읽은 타일셋의 모습은 셀이 있다(collectIssues)
        pBatch->setEntry( entry, world, uv, float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
    }

    void TileMapComponent::refreshCollision()
    {
        removePhysicsBodies(); // 다시 읽은 데이터(레이어 · 재질)로 새로 짓는다 — 칠한 칸의 셰이프만 가는 길(`rebuildChunkBody`)과 나눈다
        _chunkDirtyList.assign( static_cast<size_t>( _chunkGrid.getChunkCount() ), 1u );
        _bCollisionDirty = SW_TRUE;
        flushCollision();
    }

    void TileMapComponent::markCollisionDirty( int32 chunkIndex )
    {
        if ( chunkIndex < 0 || static_cast<size_t>( chunkIndex ) >= _chunkDirtyList.size() )
            return;
        _chunkDirtyList[static_cast<size_t>( chunkIndex )] = 1u;
        _bCollisionDirty                                   = SW_TRUE;
    }

    void TileMapComponent::flushCollision()
    {
        if ( _bCollisionDirty == SW_FALSE )
            return;
        _bCollisionDirty = SW_FALSE;
        vector<uint8> solidList;
        TileGridUtil::makeSolidMask( getTileSet(), _brushIndices, solidList );
        TileGridUtil::mergeSolidRectangles( solidList, _map._width, _map._height, _solidRects );
        TileGridUtil::traceSolidOutline( solidList, _map._width, _map._height, _outlineEdges );

        GameObjectManager* pManager = findMutableManager();
        if ( _bGenerateColliders == false || pManager == nullptr )
        {
            removePhysicsBodies();
            _chunkDirtyList.assign( _chunkDirtyList.size(), 0u );
            return;
        }
        // 타일 충돌은 씬의 2D 물리 씬의 정적 바디다(유니티 TilemapCollider2D) — 강체를 막고, 2D 콜라이더(센서)가 겹침으로 본다.
        // 청크마다 바디 하나(셰이프 여럿)라 칸 하나를 칠하면 그 청크만 다시 만든다 — 다른 청크에 닿은 쌍은 End → Begin 을 거짓으로 받지 않는다
        // (유니티 TilemapCollider2D 의 늦은 반영 · Godot TileMapLayer 의 사분면 바디).
        IPhysicsScene2D* pScene = pManager->getSubsystem<sw::ScenePhysicsSubsystem>().getScene2D();
        if ( pScene == nullptr )
            return;
        _chunkBodies.resize( static_cast<size_t>( _chunkGrid.getChunkCount() ) );
        for ( int32 chunkIndex = 0; chunkIndex < _chunkGrid.getChunkCount(); ++chunkIndex )
        {
            if ( _chunkDirtyList[static_cast<size_t>( chunkIndex )] != 0 )
                rebuildChunkBody( chunkIndex, solidList, *pScene );
            _chunkDirtyList[static_cast<size_t>( chunkIndex )] = 0u;
        }
    }

    void TileMapComponent::rebuildChunkBody( int32 chunkIndex, const vector<uint8>& solidList, IPhysicsScene2D& scene )
    {
        PhysicsBodyHandle& body = _chunkBodies[static_cast<size_t>( chunkIndex )];
        float2             origin{};
        float32            angle{ 0.0f };
        computeColliderFrame( origin, angle, _colliderScale );
        PhysicsBodyDesc2D desc;
        appendChunkShapes( chunkIndex, solidList, desc._shapeList );
        if ( scene.isBodyValid( body ) )
        {
            // 단단한 칸이 남으면 바디는 두고 셰이프만 간다 — 다시 만들면 이 청크에 닿아 있던 쌍마다 끝 → 시작이 난다(감사 S-4). 레이어 · 재질이 바뀌는
            // 전체 다시 짓기(`refreshCollision`)는 바디를 먼저 놓아 이 길에 오지 않는다.
            const bool bReshaped = desc._shapeList.empty() == false &&
                                   scene.setBodyShape( body, span<const PhysicsShapeDesc2D>{ desc._shapeList.data(), desc._shapeList.size() }, _colliderMaterial, 0.0f );
            if ( bReshaped )
                return;
            scene.destroyBody( body );
        }
        body = PhysicsBodyHandle{};
        if ( desc._shapeList.empty() )
            return;
        desc._position = origin;
        desc._rotation = angle;
        desc._type     = PhysicsBodyType::Static;
        desc._layer    = static_cast<uint8>( _colliderLayer );
        desc._material = _colliderMaterial;
        desc._userData = getOwner().getObjectID();
        body           = scene.createBody( desc );
    }

    void TileMapComponent::appendChunkShapes( int32 chunkIndex, const vector<uint8>& solidList, vector<PhysicsShapeDesc2D>& outShapes ) const
    {
        const TileRect     chunk   = _chunkGrid.computeChunkRect( chunkIndex );
        const GridTopology mapGrid = _map.getTopology();
        const GridTopology chunkGrid( chunk._width, chunk._height );
        vector<uint8>      chunkSolidList( static_cast<size_t>( chunkGrid.getCellCount() ), 0u );
        for ( int32 y = 0; y < chunk._height; ++y )
        {
            for ( int32 x = 0; x < chunk._width; ++x )
            {
                chunkSolidList[chunkGrid.toOffset( x, y )] = solidList[mapGrid.toOffset( chunk._x + x, chunk._y + y )];
            }
        }
        vector<TileRect> rects;
        TileGridUtil::mergeSolidRectangles( chunkSolidList, chunk._width, chunk._height, rects );
        const float32 size = getTileSet().getTileSize();
        for ( const TileRect& rect : rects )
        {
            // 셰이프는 맵 원점(오브젝트 자리) 기준이다 — 칸 (x, y) 는 오른쪽 · 아래(-Y)로 간다. 바디는 배율을 갖지 않아 축 배율을 곱한다.
            PhysicsShapeDesc2D shape;
            shape._type          = PhysicsShapeType2D::Box;
            shape._halfExtents   = float2{ static_cast<float32>( rect._width ) * size * 0.5f * MathUtil::abs( _colliderScale._x ),
                                           static_cast<float32>( rect._height ) * size * 0.5f * MathUtil::abs( _colliderScale._y ) };
            shape._localPosition = float2{ ( static_cast<float32>( chunk._x + rect._x ) + static_cast<float32>( rect._width ) * 0.5f ) * size * _colliderScale._x,
                                           -( static_cast<float32>( chunk._y + rect._y ) + static_cast<float32>( rect._height ) * 0.5f ) * size * _colliderScale._y };
            outShapes.push_back( shape );
        }
    }

    void TileMapComponent::followOwnerTransform()
    {
        GameObjectManager* pManager = findMutableManager();
        IPhysicsScene2D*   pScene   = pManager != nullptr ? pManager->getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D() : nullptr;
        if ( pScene == nullptr )
            return;
        float2  origin{};
        float32 angle{ 0.0f };
        float2  scale{};
        computeColliderFrame( origin, angle, scale );
        const bool    bScaleChanged = MathUtil::abs( scale._x - _colliderScale._x ) > MathUtil::kEpsilon || MathUtil::abs( scale._y - _colliderScale._y ) > MathUtil::kEpsilon;
        vector<uint8> solidList;
        if ( bScaleChanged )
        {
            _colliderScale = scale;
            TileGridUtil::makeSolidMask( getTileSet(), _brushIndices, solidList );
        }
        for ( int32 chunkIndex = 0; chunkIndex < static_cast<int32>( _chunkBodies.size() ); ++chunkIndex )
        {
            PhysicsBodyHandle& body = _chunkBodies[static_cast<size_t>( chunkIndex )];
            if ( pScene->isBodyValid( body ) == false )
                continue;
            if ( bScaleChanged )
            {
                // 셰이프 크기가 바뀐다 — 바디는 두고 셰이프만 간다(청크마다 바디가 있으면 단단한 칸이 있다).
                vector<PhysicsShapeDesc2D> shapes;
                appendChunkShapes( chunkIndex, solidList, shapes );
                if ( pScene->setBodyShape( body, span<const PhysicsShapeDesc2D>{ shapes.data(), shapes.size() }, _colliderMaterial, 0.0f ) == false )
                {
                    pScene->destroyBody( body );
                    body = PhysicsBodyHandle{};
                    continue;
                }
            }
            pScene->setBodyTransform( body, origin, angle );
        }
    }

    void TileMapComponent::computeColliderFrame( float2& outOrigin, float32& outAngle, float2& outScale ) const
    {
        const float4x4 world  = getWorldMatrix();
        const float3   origin = float3::transform( float3{ 0.0f, 0.0f, 0.0f }, world );
        const float3   axisX  = float3::transform( float3{ 1.0f, 0.0f, 0.0f }, world ) - origin;
        const float3   axisY  = float3::transform( float3{ 0.0f, 1.0f, 0.0f }, world ) - origin;
        outOrigin             = float2{ origin._x, origin._y };
        outAngle              = MathUtil::atan2( axisX._y, axisX._x );
        // 거울(음수 배율)은 회전으로 담지 못한다 — Y 배율의 부호로 실어 셰이프 자리를 뒤집는다(Godot 은 변환 행렬째, 유니티는 셰이프를 다시 굽는다).
        const float32 handedness = axisX._x * axisY._y - axisX._y * axisY._x;
        const float32 lengthY    = MathUtil::sqrt( axisY._x * axisY._x + axisY._y * axisY._y );
        outScale                 = float2{ MathUtil::sqrt( axisX._x * axisX._x + axisX._y * axisX._y ), handedness < 0.0f ? -lengthY : lengthY };
    }

    void TileMapComponent::removePhysicsBodies()
    {
        GameObjectManager* pManager = findMutableManager();
        IPhysicsScene2D*   pScene   = pManager != nullptr ? pManager->getSubsystem<sw::ScenePhysicsSubsystem>().findScene2D() : nullptr;
        if ( pScene != nullptr )
        {
            for ( const PhysicsBodyHandle& body : _chunkBodies )
            {
                if ( pScene->isBodyValid( body ) )
                    pScene->destroyBody( body );
            }
        }
        _chunkBodies.clear();
    }

    SW_COMPONENT_STATE_CODEC( TileMapComponent )
} // namespace sw
