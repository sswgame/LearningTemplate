#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Overworld/TileMap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/TileMap/TileGridUtil.h"
#include "Engine/World/TileMap/TileSetAsset.h"

namespace sw
{
    TileMap::TileMap()
        : _data{}
        , _listTileSolid{}
        , _mapWarpIndex{}
    {
    }

    bool TileMap::load( string_view assetRelativePath )
    {
        // 새 맵에 채우고 다 읽었을 때만 옮긴다 — 진 다시 읽기가 걷던 맵을 지우지 않는다.
        TileMapData xmlData{};
        if ( xmlData.load( AssetID{ assetRelativePath } ) == false )
            return false;
        TileMap staged;
        if ( xmlData._tileSetPath.empty() )
        {
            staged._data = std::move( xmlData );
            staged.rebuildDerived();
        }
        else
        {
            // 타일셋은 그리는 쪽(`TileMapComponent`)과 같은 공유 캐시의 한 벌이다. 충돌 칸만 만들고 쥐지 않는다.
            const shared_ptr<const TileSetAsset> pTileSet = SharedAssetCache<TileSetAsset>::acquire( xmlData._tileSetPath ).snapshot();
            if ( pTileSet == nullptr || staged.assign( xmlData, *pTileSet ) == false )
                return false;
        }
        *this = std::move( staged );
        return true;
    }

    bool TileMap::assign( const TileMapData& data, const TileSetAsset& tileSet )
    {
        _data = data; // 파생 표는 `rebuildDerived` 가 통째로 다시 만든다 — 먼저 비울 필요가 없다
        rebuildDerived();
        if ( _data._tileSetPath.empty() )
            return true;
        if ( addSolidLayer( _data, tileSet ) )
            return true;
        clear();
        return false;
    }

    bool TileMap::addSolidLayer( const TileMapData& layer, const TileSetAsset& tileSet )
    {
        if ( layer._width != _data._width || layer._height != _data._height )
        {
            SW_LOG_ERROR_ID( "TileMap.TileLayerXBut", "Tile layer '%#' is %#x%# but the map '%#' is %#x%#", layer._sourcePath, layer._width, layer._height, _data._sourcePath,
                             _data._width, _data._height );
            return false;
        }
        vector<uint16> listBrushIndex;
        if ( layer.mapTileCells( tileSet, listBrushIndex ) == false )
            return false;
        vector<uint8> listSolid;
        TileGridUtil::makeSolidMask( tileSet, listBrushIndex, listSolid );
        if ( listSolid.size() != _listTileSolid.size() )
        {
            SW_LOG_ERROR_ID( "TileMap.TileLayerCellsBut", "Tile layer '%#' has %# cells but the map '%#' has %#", layer._sourcePath, static_cast<uint32>( listSolid.size() ), _data._sourcePath,
                             static_cast<uint32>( _listTileSolid.size() ) );
            return false;
        }
        for ( size_t cellIndex = 0; cellIndex < listSolid.size(); ++cellIndex )
        {
            _listTileSolid[cellIndex] = static_cast<uint8>( _listTileSolid[cellIndex] | listSolid[cellIndex] );
        }
        return true;
    }

    void TileMap::clear()
    {
        _data = TileMapData{};
        rebuildDerived();
    }

    void TileMap::resize( int32 width, int32 height )
    {
        // 크기 상한은 `TileMapData` 가 기준이다. 로더와 에디터(`TileMapPanel::resize`)가 같은 값을 본다.
        if ( _data.resetTiles( width, height ) == false )
        {
            SW_LOG_WARNING_ID( "TileMap.TileMapResizeXBeyond", "TileMap resize %#x%# is beyond the supported tile count (%#)",
                               width, height, TileMapData::kMaxTileCount );
            return;
        }
        rebuildDerived();
    }

    bool TileMap::isFlagSet( TileFlagLayer layer, int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        return cellIndex.has_value() && _data.getFlagLayer( layer )[*cellIndex] != 0;
    }

    bool TileMap::isWalkable( int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        return cellIndex.has_value() && _data.getFlagLayer( TileFlagLayer::Walkable )[*cellIndex] != 0 && _listTileSolid[*cellIndex] == 0;
    }

    bool TileMap::isEncounterTile( int32 x, int32 y ) const
    {
        return isFlagSet( TileFlagLayer::Encounter, x, y );
    }

    bool TileMap::isPassThrough( int32 x, int32 y ) const
    {
        return isFlagSet( TileFlagLayer::PassThrough, x, y );
    }

    bool TileMap::isSolid( int32 x, int32 y ) const
    {
        return isWalkable( x, y ) == false;
    }

    void TileMap::rebuildDerived()
    {
        _listTileSolid.assign( _data.getFlagLayer( TileFlagLayer::Walkable ).size(), 0 );
        rebuildWarpIndex();
    }

    void TileMap::rebuildWarpIndex()
    {
        _mapWarpIndex.clear();
        for ( size_t index = 0; index < _data._listWarp.size(); ++index )
        {
            _mapWarpIndex[MathUtil::packInt32Pair( _data._listWarp[index]._tileX, _data._listWarp[index]._tileY )] = index;
        }
    }

    const TileWarp* TileMap::findWarp( int32 x, int32 y ) const
    {
        auto it = _mapWarpIndex.find( MathUtil::packInt32Pair( x, y ) );
        if ( it != _mapWarpIndex.end() && it->second < _data._listWarp.size() )
            return &_data._listWarp[it->second];
        return nullptr;
    }

    OverworldTileVisual TileMap::getTileVisual( int32 x, int32 y ) const
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        if ( cellIndex.has_value() == false )
            return {};
        return _data._listVisual[*cellIndex];
    }

    void TileMap::setFlag( TileFlagLayer layer, int32 x, int32 y, bool bSet )
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        if ( cellIndex.has_value() )
            _data.getFlagLayer( layer )[*cellIndex] = bSet ? 1 : 0;
    }

    void TileMap::setWalkable( int32 x, int32 y, bool bWalkable )
    {
        setFlag( TileFlagLayer::Walkable, x, y, bWalkable );
    }

    void TileMap::setEncounter( int32 x, int32 y, bool bEncounter )
    {
        setFlag( TileFlagLayer::Encounter, x, y, bEncounter );
    }

    void TileMap::setPassThrough( int32 x, int32 y, bool bPassThrough )
    {
        setFlag( TileFlagLayer::PassThrough, x, y, bPassThrough );
    }

    void TileMap::setTileVisual( int32 x, int32 y, const OverworldTileVisual& visual )
    {
        const optional<size_t> cellIndex = getTopology().findOffset( x, y );
        if ( cellIndex.has_value() )
            _data._listVisual[*cellIndex] = visual;
    }

    void TileMap::setOrUpdateWarp( const TileWarp& warp )
    {
        auto it = _mapWarpIndex.find( MathUtil::packInt32Pair( warp._tileX, warp._tileY ) );
        if ( it != _mapWarpIndex.end() && it->second < _data._listWarp.size() )
        {
            _data._listWarp[it->second] = warp;
            return;
        }
        _mapWarpIndex[MathUtil::packInt32Pair( warp._tileX, warp._tileY )] = _data._listWarp.size();
        _data._listWarp.push_back( warp );
    }

    void TileMap::removeWarp( int32 x, int32 y )
    {
        VectorUtil::removeIf( _data._listWarp, [x, y]( const TileWarp& warp )
        { return warp._tileX == x && warp._tileY == y; } );
        rebuildWarpIndex();
    }

    void TileMap::paintEdgeWarpPreset( int32 edge, string_view targetMap, int32 tx, int32 ty )
    {
        const bool bInvalidWarpArguments = _data._width <= 0 || _data._height <= 0 || targetMap.empty();
        if ( bInvalidWarpArguments )
            return;
        AssetRef<TileMapData> target;
        if ( target.assign( targetMap ) == false )
            return; // 타일맵이 아니다(오류는 `assign` 이 남긴다). 빈 대상으로 칠하면 같은 맵 워프가 된다

        auto placeWarp = [&]( int32 tileX, int32 tileY )
        {
            setWalkable( tileX, tileY, true );
            TileWarp warp{};
            warp._tileX       = tileX;
            warp._tileY       = tileY;
            warp._targetMap   = target;
            warp._targetTileX = tx;
            warp._targetTileY = ty;
            setOrUpdateWarp( warp );
        };

        switch ( edge )
        {
            case 0: // N
            {
                for ( int32 tileX = 0; tileX < _data._width; ++tileX )
                {
                    placeWarp( tileX, 0 );
                }
                break;
            }
            case 1: // E
            {
                for ( int32 tileY = 0; tileY < _data._height; ++tileY )
                {
                    placeWarp( _data._width - 1, tileY );
                }
                break;
            }
            case 2: // S
            {
                for ( int32 tileX = 0; tileX < _data._width; ++tileX )
                {
                    placeWarp( tileX, _data._height - 1 );
                }
                break;
            }
            case 3: // W
            {
                for ( int32 tileY = 0; tileY < _data._height; ++tileY )
                {
                    placeWarp( 0, tileY );
                }
                break;
            }
            default:
            {
                break;
            }
        }
    }
} // namespace sw
