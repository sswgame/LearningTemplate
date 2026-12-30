#include "pch.h"

#include "Editor/Panels/Asset/TileMap/Model/TileMapViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/PackedValues.h"
#include "Core/Memory/Memory.h"
#include "Core/Spatial/GridTopology.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Commands/Asset/EditorToolAssetCommands.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/TileMap/TileSetAsset.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    /** @brief 레이어마다의 칠하기 · 스포이트 · 채우기 비교값 · 커서 글 · 칸 색입니다. */
    struct TileMapViewModel::LayerOps
    {
        struct Row
        {
            const utf8* _pFixedName; ///< 레이어 목록의 이름(`kFixedName`). 플래그 · 데이터 레이어는 여러 줄이라 nullptr
            bool ( *_paintStroke )( TileMapViewModel& self );
            void ( *_collectCellValues )( const TileMapViewModel& self, vector<uint64>& outListValue );
            void ( *_pickCell )( TileMapViewModel& self, int32 x, int32 y );
            /** @brief 칸의 값을 좌표 뒤에 붙입니다. 값이 없으면 붙이지 않습니다. */
            void ( *_appendCellValue )( const TileMapViewModel& self, int32 x, int32 y, StringBuilder<constant::buffer::kMax256>& outText );
            CellSwatch ( *_findSwatch )( const TileMapViewModel& self, int32 x, int32 y );
        };

        /** @brief 레이어 하나의 구현입니다(함수 이름이 `Row` 의 칸 이름이다). 레이어를 더하면 아래에 특수화 하나를 더한다(빠지면 표가 컴파일되지 않는다). */
        template <PaintLayer kLayer>
        struct Of;

        static const Row&                        getRow( PaintLayer layer ) { return getRows()[layer]; }
        static const EnumArray<PaintLayer, Row>& getRows();

    protected:
        static constexpr int32 kMaxByte = 255;

        static constexpr uint32 kOpaqueAlphaMask = 0xFF000000u;

        [[nodiscard]] static bool isSameVisual( const TileMapData::Visual& first, const TileMapData::Visual& second )
        {
            return first._height == second._height && first._atlasID == second._atlasID && first._tintR == second._tintR && first._tintG == second._tintG && first._tintB == second._tintB;
        }

        /** @brief 획의 셀을 한 칸씩 칠합니다. 하나라도 바꿨으면 true 입니다. */
        template <bool ( *kPaintCell )( TileMapViewModel&, int32, int32 )>
        static bool paintEachCell( TileMapViewModel& self )
        {
            bool bEdited = false;
            for ( const int2& cell : self._stroke.getCells() )
            {
                if ( self.isInBounds( cell._x, cell._y ) && kPaintCell( self, cell._x, cell._y ) )
                    bEdited = true;
            }
            return bEdited;
        }
    };

    template <>
    struct TileMapViewModel::LayerOps::Of<TileMapViewModel::PaintLayer::Visual> : LayerOps
    {
        static constexpr const utf8* kFixedName = "Visual";

        static bool paintStroke( TileMapViewModel& self ) { return paintEachCell<&Of::paintCell>( self ); }
        static bool paintCell( TileMapViewModel& self, int32 x, int32 y )
        {
            // 지우기는 새 칸의 값으로 되돌린다(데이터 레이어의 지우기와 같다). 칸은 0..255 를 적는다고 알리므로 묶는다 - 그대로 자르면 -1 이 255, 300 이 44 가 됐다.
            TileMapData::Visual visual{};
            if ( self._brush._bErase == false )
            {
                visual._height  = static_cast<uint8>( MathUtil::clamp( self._brush._height, 0, kMaxByte ) );
                visual._atlasID = static_cast<uint8>( MathUtil::clamp( self._brush._atlasID, 0, kMaxByte ) );
                // 틴트는 반올림한다. 내리면 스포이트로 집어 칠할 때마다 값이 한 단계씩 줄어든다.
                visual._tintR = unorm8::fromFloat( self._brush._arrTint[0] ).getRaw();
                visual._tintG = unorm8::fromFloat( self._brush._arrTint[1] ).getRaw();
                visual._tintB = unorm8::fromFloat( self._brush._arrTint[2] ).getRaw();
            }
            const size_t tileIndex = self.getIndexOf( x, y );
            if ( isSameVisual( self._map._listVisual[tileIndex], visual ) )
                return false;
            self._map._listVisual[tileIndex] = visual;
            return true;
        }

        static void collectCellValues( const TileMapViewModel& self, vector<uint64>& outListValue )
        {
            for ( size_t cellIndex = 0; cellIndex < outListValue.size(); ++cellIndex )
            {
                const TileMapData::Visual& visual = self._map._listVisual[cellIndex];
                outListValue[cellIndex]           = ( static_cast<uint64>( visual._height ) << 32 ) | ( static_cast<uint64>( visual._atlasID ) << 24 ) |
                                                    ( static_cast<uint64>( visual._tintR ) << 16 ) | ( static_cast<uint64>( visual._tintG ) << 8 ) | visual._tintB;
            }
        }

        static void pickCell( TileMapViewModel& self, int32 x, int32 y )
        {
            const TileMapData::Visual& visual = self._map._listVisual[self.getIndexOf( x, y )];
            self._brush._height               = visual._height;
            self._brush._atlasID              = visual._atlasID;
            self._brush._arrTint[0]           = unorm8::fromRaw( visual._tintR ).toFloat();
            self._brush._arrTint[1]           = unorm8::fromRaw( visual._tintG ).toFloat();
            self._brush._arrTint[2]           = unorm8::fromRaw( visual._tintB ).toFloat();
            self._brush._bErase               = false;
        }

        static void appendCellValue( const TileMapViewModel& self, int32 x, int32 y, StringBuilder<constant::buffer::kMax256>& outText )
        {
            const TileMapData::Visual& visual = self._map._listVisual[self.getIndexOf( x, y )];
            outText.appendFormat( ": %# / %#", static_cast<int32>( visual._height ), static_cast<int32>( visual._atlasID ) );
        }

        static CellSwatch findSwatch( const TileMapViewModel& self, int32 x, int32 y )
        {
            const TileMapData::Visual& visual = self._map._listVisual[self.getIndexOf( x, y )];
            return CellSwatch{ Color::fromBytes( visual._tintR, visual._tintG, visual._tintB ), false };
        }
    };

    template <>
    struct TileMapViewModel::LayerOps::Of<TileMapViewModel::PaintLayer::Warp> : LayerOps
    {
        static constexpr const utf8* kFixedName = "Warp";

        /** @brief 워프는 셀 목록으로 한 번에 칠한다(셀 색인을 셀마다 짓지 않는다). */
        static bool paintStroke( TileMapViewModel& self ) { return self.paintWarpCells( self._stroke.getCells(), self._brush._warp, self._brush._bErase ); }

        static void collectCellValues( const TileMapViewModel& self, vector<uint64>& outListValue )
        {
            for ( const TileMapData::Warp& warp : self._map._listWarp )
            {
                if ( self.isInBounds( warp._tileX, warp._tileY ) )
                    outListValue[self.getIndexOf( warp._tileX, warp._tileY )] = 1;
            }
        }

        static void pickCell( TileMapViewModel& self, int32 x, int32 y )
        {
            const TileMapData::Warp* pWarp = self.findWarpAt( x, y );
            self._brush._bErase            = pWarp == nullptr;
            if ( pWarp != nullptr )
            {
                self._brush._warp._target = pWarp->_targetMap.c_str();
                self._brush._warp._tileX  = pWarp->_targetTileX;
                self._brush._warp._tileY  = pWarp->_targetTileY;
            }
        }

        static void appendCellValue( const TileMapViewModel& self, int32 x, int32 y, StringBuilder<constant::buffer::kMax256>& outText )
        {
            const TileMapData::Warp* pWarp = self.findWarpAt( x, y );
            if ( pWarp != nullptr )
                outText.appendFormat( ": %# (%#, %#)", pWarp->_targetMap.path(), pWarp->_targetTileX, pWarp->_targetTileY );
        }

        static CellSwatch findSwatch( const TileMapViewModel& self, int32 x, int32 y )
        {
            return CellSwatch{ nullopt, self.findWarpAt( x, y ) != nullptr }; // 색인은 워프 목록이 바뀔 때만 다시 짓는다
        }
    };

    template <>
    struct TileMapViewModel::LayerOps::Of<TileMapViewModel::PaintLayer::Tile> : LayerOps
    {
        static constexpr const utf8* kFixedName = "Tile";

        static bool paintStroke( TileMapViewModel& self ) { return paintEachCell<&Of::paintCell>( self ); }
        static bool paintCell( TileMapViewModel& self, int32 x, int32 y )
        {
            const vector<TileBrush>& listBrush     = self._tileSet.getBrushes();
            const bool               bBrushInRange = VectorUtil::isValidIndex( listBrush, self._brush._tileBrushIndex );
            if ( self._brush._bErase == false && bBrushInRange == false )
                return false;
            const string_view brushName = self._brush._bErase ? string_view{} : string_view( listBrush[static_cast<size_t>( self._brush._tileBrushIndex )]._name.c_str() );
            if ( self._map.getTileBrushName( x, y ) == brushName )
                return false;                                // 끌어 칠할 때 같은 셀을 프레임마다 되돌리기 기록에 넣지 않는다
            (void)self._map.setTileBrush( x, y, brushName ); // 범위는 `paintEachCell` 이 봤다
            self._bBrushIndexStale = SW_TRUE;
            return true;
        }

        static void collectCellValues( const TileMapViewModel& self, vector<uint64>& outListValue )
        {
            // 맵의 팔레트 번호로 비교한다 - 타일셋 번호로 옮기면 타일셋에 없는 브러시가 빈 칸과 한 영역이 되어 채우기에 덮였다.
            for ( size_t cellIndex = 0; cellIndex < outListValue.size() && cellIndex < self._map._listTileCell.size(); ++cellIndex )
            {
                outListValue[cellIndex] = self._map._listTileCell[cellIndex];
            }
        }

        static void pickCell( TileMapViewModel& self, int32 x, int32 y )
        {
            const string_view      brushName = self._map.getTileBrushName( x, y );
            const optional<uint32> found     = brushName.empty() ? nullopt : self._tileSet.findBrush( hashed_string( brushName ) );
            self._brush._bErase              = found.has_value() == false;
            if ( found.has_value() )
                self._brush._tileBrushIndex = static_cast<int32>( *found );
        }

        static void appendCellValue( const TileMapViewModel& self, int32 x, int32 y, StringBuilder<constant::buffer::kMax256>& outText )
        {
            const string_view brushName = self._map.getTileBrushName( x, y );
            if ( brushName.empty() == false )
                outText.appendFormat( ": %#", brushName );
        }

        /** @brief 타일 레이어의 칸은 창이 셀마다 덧그립니다(아틀라스 이미지, 없으면 브러시 색 + 규칙이 고른 셀 번호). */
        static CellSwatch findSwatch( const TileMapViewModel&, int32, int32 ) { return CellSwatch{}; }
    };

    template <>
    struct TileMapViewModel::LayerOps::Of<TileMapViewModel::PaintLayer::Flag> : LayerOps
    {
        static constexpr const utf8* kFixedName = nullptr;

        static bool paintStroke( TileMapViewModel& self ) { return paintEachCell<&Of::paintCell>( self ); }
        static bool paintCell( TileMapViewModel& self, int32 x, int32 y )
        {
            uint8&      flag  = self._map.getFlagLayer( self._flagLayer )[self.getIndexOf( x, y )];
            const uint8 value = self._brush._bErase ? 0 : 1;
            if ( flag == value )
                return false;
            flag = value;
            return true;
        }

        static void collectCellValues( const TileMapViewModel& self, vector<uint64>& outListValue )
        {
            const vector<uint8>& listFlag = self._map.getFlagLayer( self._flagLayer );
            for ( size_t cellIndex = 0; cellIndex < outListValue.size(); ++cellIndex )
            {
                outListValue[cellIndex] = listFlag[cellIndex];
            }
        }

        static void pickCell( TileMapViewModel& self, int32 x, int32 y )
        {
            self._brush._bErase = self._map.getFlagLayer( self._flagLayer )[self.getIndexOf( x, y )] == 0;
        }

        static void appendCellValue( const TileMapViewModel& self, int32 x, int32 y, StringBuilder<constant::buffer::kMax256>& outText )
        {
            outText.appendFormat( ": %#", static_cast<int32>( self._map.getFlagLayer( self._flagLayer )[self.getIndexOf( x, y )] ) );
        }

        static CellSwatch findSwatch( const TileMapViewModel& self, int32 x, int32 y )
        {
            const TileFlagLayerInfo& info = EnumNameCache::getEnumData<TileFlagLayerInfo>( self._flagLayer );
            const uint32             rgb  = self._map.getFlagLayer( self._flagLayer )[self.getIndexOf( x, y )] != 0 ? info._onColorRGB : info._offColorRGB;
            return CellSwatch{ Color::fromArgb( kOpaqueAlphaMask | rgb ), false };
        }
    };

    template <>
    struct TileMapViewModel::LayerOps::Of<TileMapViewModel::PaintLayer::Data> : LayerOps
    {
        static constexpr const utf8* kFixedName = nullptr;

        static bool paintStroke( TileMapViewModel& self ) { return paintEachCell<&Of::paintCell>( self ); }
        static bool paintCell( TileMapViewModel& self, int32 x, int32 y )
        {
            if ( self.isDataLayerSelected() == false )
                return false;
            // 지우기는 그 레이어의 기본값으로 되돌린다(0 이 아니다 — 기본값은 맵 데이터가 정한다).
            const int32 value = self._brush._bErase ? self._map._listDataLayer[static_cast<size_t>( self._dataLayerIndex )]._defaultValue : self._brush._dataValue;
            int32       current{ 0 };
            if ( self._map.tryGetCellData( self._dataLayerIndex, x, y, current ) && current == value )
                return false; // 끌어 칠할 때 같은 셀을 프레임마다 되돌리기 기록에 넣지 않는다
            (void)self._map.setCellData( self._dataLayerIndex, x, y, value );
            return true;
        }

        static void collectCellValues( const TileMapViewModel& self, vector<uint64>& outListValue )
        {
            if ( self.isDataLayerSelected() == false )
                return;
            const vector<int32>& listValue = self._map._listDataLayer[static_cast<size_t>( self._dataLayerIndex )]._listValue;
            for ( size_t cellIndex = 0; cellIndex < outListValue.size() && cellIndex < listValue.size(); ++cellIndex )
            {
                outListValue[cellIndex] = static_cast<uint64>( static_cast<uint32>( listValue[cellIndex] ) );
            }
        }

        static void pickCell( TileMapViewModel& self, int32 x, int32 y )
        {
            int32 value = 0;
            if ( self._map.tryGetCellData( self._dataLayerIndex, x, y, value ) )
            {
                self._brush._dataValue = value;
                self._brush._bErase    = false;
            }
        }

        static void appendCellValue( const TileMapViewModel& self, int32 x, int32 y, StringBuilder<constant::buffer::kMax256>& outText )
        {
            int32 value = 0;
            if ( self._map.tryGetCellData( self._dataLayerIndex, x, y, value ) )
                outText.appendFormat( ": %#", value );
        }

        static CellSwatch findSwatch( const TileMapViewModel& self, int32 x, int32 y )
        {
            // 기본값인 칸은 빈 칸 색, 기본값과 다른 칸은 데이터 색이다(값은 스포이트로 읽는다).
            int32 value = 0;
            if ( self._map.tryGetCellData( self._dataLayerIndex, x, y, value ) == false )
                return CellSwatch{};
            return CellSwatch{ nullopt, value != self._map._listDataLayer[static_cast<size_t>( self._dataLayerIndex )]._defaultValue };
        }
    };

    const EnumArray<TileMapViewModel::PaintLayer, TileMapViewModel::LayerOps::Row>& TileMapViewModel::LayerOps::getRows()
    {
        static constexpr auto kArrRow = EnumArray<PaintLayer, Row>::makeEach( []( auto key )
        {
            using Layer = Of<decltype( key )::value>;
            return Row{ Layer::kFixedName, &Layer::paintStroke, &Layer::collectCellValues, &Layer::pickCell, &Layer::appendCellValue, &Layer::findSwatch };
        } );
        return kArrRow;
    }

    TileMapCanvasView::TileMapCanvasView()
        : _pan{ kMargin, kMargin }
        , _zoom{ 1.0f }
    {
    }

    void TileMapCanvasView::reset()
    {
        _pan  = float2{ kMargin, kMargin };
        _zoom = 1.0f;
    }

    void TileMapCanvasView::applyWheel( float32 wheel, const float2& pointer )
    {
        const float32 oldZoom = _zoom;
        _zoom                 = MathUtil::clamp( _zoom * ( 1.0f + kWheelZoomStep * wheel ), kMinZoom, kMaxZoom );
        const float32 ratio   = _zoom / oldZoom;
        _pan._x               = pointer._x - ( pointer._x - _pan._x ) * ratio;
        _pan._y               = pointer._y - ( pointer._y - _pan._y ) * ratio;
    }

    void TileMapCanvasView::applyDrag( const float2& delta )
    {
        _pan._x += delta._x;
        _pan._y += delta._y;
    }

    TileMapViewModel::TileMapViewModel()
        : _pathBuffer{}
        , _nameBuffer{ "Untitled" }
        , _arrEdgePreset{}
        , _map{}
        , _tileSetBuffer{}
        , _tileSet{}
        , _loadedTileSet{}
        , _listBrushIndex{}
        , _listCellValue{}
        , _brush{}
        , _mapInput{}
        , _stroke{}
        , _warpIndex{}
        , _dataLayerIndex{ 0 }
        , _layer{ PaintLayer::Flag }
        , _flagLayer{ TileFlagLayer::Walkable }
        , _bBrushIndexStale{ SW_TRUE }
    {
        const EditorToolDefaults& editorToolDefaults = editor::EditorSubsystem::getSubsystem<EditorToolDefaults>();
        if ( editorToolDefaults._defaultMap.isSet() )
            _pathBuffer = editorToolDefaults._defaultMap.c_str();
        if ( editorToolDefaults._warpMap.isSet() )
            _brush._warp._target = editorToolDefaults._warpMap.c_str();
        (void)resize( kNewMapSide, kNewMapSide ); // 상한 안이다
    }

    expected<ReadResult, string> TileMapViewModel::readDocument( string_view path, TileMapData& outStaged, string& outStatus ) const
    {
        // 경로가 없으면 새 맵(기본 8x8)이다. 패널은 연 문서의 경로를 넘긴다(Load 단추는 경로 칸을 열기 길로 넘긴다).
        if ( path.empty() )
        {
            outStaged = makeNewMap();
            return ReadResult::Missing;
        }
        const ReadResult result = EditorToolAssetCommands::loadToolDocument( outStaged, path, &outStatus );
        if ( result == ReadResult::Missing )
            outStaged = makeNewMap(); // 새 문서다. 앞 문서의 내용으로 시작하면 저장할 때 그 내용이 새 파일에 쓰인다
        return result;
    }

    void TileMapViewModel::applyDocument( string_view path, TileMapData&& staged, ReadResult /*result*/ ) noexcept
    {
        applyMapData( std::move( staged ) );
        _pathBuffer = path; // 없는 파일(`Missing`)도 그 자리가 새 맵의 저장 자리다. 빈 경로의 새 맵은 저장 자리가 없다
    }

    bool TileMapViewModel::saveDocument( AssetWriter& writer )
    {
        const bool bSaved = EditorToolAssetCommands::saveToolDocument( writer, captureMapData(), _pathBuffer.c_str() );
        _status           = EditorToolAssetCommands::describeSaveResult( bSaved, _pathBuffer.c_str() );
        return bSaved;
    }

    string TileMapViewModel::captureText() const
    {
        return captureMapData().toXML();
    }

    bool TileMapViewModel::applyText( string_view text )
    {
        TileMapData restored;
        if ( text.empty() == false && restored.loadFromDetachedText( text ) == false )
        {
            SW_LOG_WARNING_ID( "TileMapViewModel.TileMapUndoSnapshot", "Tile map undo snapshot could not be read - the map is left as it was" );
            return false;
        }
        applyMapData( std::move( restored ) );
        return true;
    }

    bool TileMapViewModel::applyInputSize()
    {
        return getEditRecorder().edit( "Resize Tile Map", [&]
        {
            return resize( MathUtil::max( 1, _mapInput._width ), MathUtil::max( 1, _mapInput._height ) );
        } );
    }

    bool TileMapViewModel::applyInputSpawn()
    {
        return getEditRecorder().edit( "Set Tile Map Spawn", [&]
        {
            if ( isInBounds( _mapInput._spawnX, _mapInput._spawnY ) == false )
            {
                _mapInput.readSpawn( _map );
                _status = SW_LOCKEY( "EditorTileMap", "SpawnOutsideStatus" );
                return false;
            }
            const bool bEdited = _mapInput._spawnX != _map._spawnX || _mapInput._spawnY != _map._spawnY;
            _map._spawnX       = _mapInput._spawnX;
            _map._spawnY       = _mapInput._spawnY;
            return bEdited;
        } );
    }

    bool TileMapViewModel::applyToolInput( const ToolInput& input )
    {
        return getEditRecorder().edit( "Paint Tile Map", [&]
        {
            const int2& hoverCell = input._hoverCell;
            switch ( _stroke.update( input, int2{ _map._width, _map._height }, isInBounds( hoverCell._x, hoverCell._y ) ) )
            {
                case ToolStroke::Action::None:
                {
                    return false;
                }
                case ToolStroke::Action::PaintCells:
                {
                    return paintStrokeCells();
                }
                case ToolStroke::Action::Fill:
                {
                    collectCellValues( _listCellValue );
                    TileMapViewModel::collectFloodFillCells( _listCellValue, _map._width, _map._height, hoverCell, _stroke.editCells() );
                    return paintStrokeCells();
                }
                case ToolStroke::Action::Pick:
                {
                    pickCell( hoverCell._x, hoverCell._y );
                    return false;
                }
            }
            return false;
        } );
    }

    bool TileMapViewModel::paintStrokeCells()
    {
        return LayerOps::getRow( _layer )._paintStroke( *this );
    }

    void TileMapViewModel::collectCellValues( vector<uint64>& outListValue )
    {
        outListValue.assign( static_cast<size_t>( _map._width ) * static_cast<size_t>( _map._height ), 0 );
        LayerOps::getRow( _layer )._collectCellValues( *this, outListValue );
    }

    void TileMapViewModel::pickCell( int32 x, int32 y )
    {
        LayerOps::getRow( _layer )._pickCell( *this, x, y );
    }

    bool TileMapViewModel::addDataLayer( string_view name, int32 defaultValue )
    {
        return getEditRecorder().edit( "Add Tile Map Data Layer", [&]
        {
            // 빈 이름 · 겹치는 이름은 맵이 거절한다 — 읽기도 같은 규칙으로 거절하므로 저장할 수 없는 맵을 만들지 않는다.
            if ( _map.addDataLayer( name, defaultValue ) == false )
            {
                _status = SW_LOCKEY( "EditorTileMap", "DataLayerRejectedStatus" );
                return false;
            }
            _layer          = PaintLayer::Data;
            _dataLayerIndex = static_cast<int32>( _map._listDataLayer.size() ) - 1;
            return true;
        } );
    }

    bool TileMapViewModel::removeSelectedDataLayer()
    {
        return getEditRecorder().edit( "Remove Tile Map Data Layer", [&]
        {
            if ( isDataLayerSelected() == false )
                return false;
            VectorUtil::removeAt( _map._listDataLayer, _dataLayerIndex );
            _dataLayerIndex = MathUtil::min( _dataLayerIndex, static_cast<int32>( _map._listDataLayer.size() ) - 1 );
            if ( _dataLayerIndex < 0 )
                fallBackToFlagLayer();
            return true;
        } );
    }

    bool TileMapViewModel::useTileSetInput()
    {
        return getEditRecorder().edit( "Set Tile Set", [&]
        {
            const string path = _tileSetBuffer.c_str();
            if ( path == _map._tileSetPath )
                return false;
            // 런타임과 같은 공유 캐시의 한 벌로 읽어 본다(쥐지 않는다).
            if ( path.empty() == false && SharedAssetCache<TileSetAsset>::load( path ).snapshot() == nullptr )
            {
                _status = SW_LOCKEYFORMAT( "EditorTileMap", "TileSetReadFailed", TextArgumentList().addText( "path", path ) );
                return false;
            }
            _map._tileSetPath = path;
            refreshTileSet();
            return true;
        } );
    }

    uint32 TileMapViewModel::countSelectedFlagCells() const
    {
        if ( _layer != PaintLayer::Flag )
            return 0;
        uint32 count{ 0 };
        for ( const uint8 value : _map.getFlagLayer( _flagLayer ) )
        {
            if ( value != 0 )
                ++count;
        }
        return count;
    }

    uint32 TileMapViewModel::countDataCells() const
    {
        uint32 count{ 0 };
        for ( const TileMapData::DataLayer& dataLayer : _map._listDataLayer )
        {
            for ( const int32 value : dataLayer._listValue )
            {
                if ( value != dataLayer._defaultValue )
                    ++count;
            }
        }
        return count;
    }

    bool TileMapViewModel::resize( int32 width, int32 height )
    {
        // 크기는 Width/Height 필드에서 그대로 온다. 상한과 그 이유는 `TileMapData::kMaxTileCount` 에 있다.
        if ( TileMapData::isSizeSupported( width, height ) == false )
        {
            _status = SW_LOCKEY( "EditorTileMap", "SizeOutOfRange" );
            SW_LOG_WARNING_ID( "TileMapViewModel.TileMapResizeXBeyond", "TileMap resize %#x%# is beyond the supported tile count (%#)",
                               width, height, TileMapData::kMaxTileCount );
            return false;
        }
        if ( width == _map._width && height == _map._height )
        {
            _mapInput.readSize( _map ); // 1 로 올린 칸이 그 값을 보인다
            return false;
        }

        const TileMapData oldMap = _map;
        (void)_map.resetTiles( width, height ); // 크기는 위에서 봤다
        const int32 keptWidth  = MathUtil::min( oldMap._width, width );
        const int32 keptHeight = MathUtil::min( oldMap._height, height );
        for ( int32 cellY = 0; cellY < keptHeight; ++cellY )
        {
            for ( int32 cellX = 0; cellX < keptWidth; ++cellX )
            {
                const size_t oldIndex = static_cast<size_t>( cellY ) * static_cast<size_t>( oldMap._width ) + static_cast<size_t>( cellX );
                const size_t newIndex = getIndexOf( cellX, cellY );
                for ( const TileFlagLayer layer : EnumRange<TileFlagLayer>{} )
                {
                    _map.getFlagLayer( layer )[newIndex] = oldMap.getFlagLayer( layer )[oldIndex];
                }
                _map._listVisual[newIndex] = oldMap._listVisual[oldIndex];
                for ( size_t layerIndex = 0; layerIndex < _map._listDataLayer.size(); ++layerIndex )
                {
                    _map._listDataLayer[layerIndex]._listValue[newIndex] = oldMap._listDataLayer[layerIndex]._listValue[oldIndex];
                }
                if ( oldIndex < oldMap._listTileCell.size() )
                    _map._listTileCell[newIndex] = oldMap._listTileCell[oldIndex];
            }
        }
        for ( const TileMapData::Warp& warp : oldMap._listWarp )
        {
            if ( isInBounds( warp._tileX, warp._tileY ) )
                _map._listWarp.push_back( warp );
        }
        _warpIndex.invalidate();
        _bBrushIndexStale = SW_TRUE;
        // 맵 밖 스폰은 읽기가 거절한다 - 그대로 두면 저장도 되돌리기(스냅숏 읽기)도 실패한다.
        _map._spawnX = MathUtil::min( _map._spawnX, width - 1 );
        _map._spawnY = MathUtil::min( _map._spawnY, height - 1 );
        _mapInput.readSize( _map );
        _mapInput.readSpawn( _map );
        return true;
    }

    TileMapData TileMapViewModel::makeNewMap()
    {
        TileMapData newMap;
        (void)newMap.resetTiles( kNewMapSide, kNewMapSide ); // 상한 안이다
        newMap._name = "Untitled";
        return newMap;
    }

    TileMapData TileMapViewModel::captureMapData() const
    {
        TileMapData data = _map;
        data._name       = _nameBuffer.c_str();
        return data;
    }

    void TileMapViewModel::applyMapData( TileMapData data )
    {
        _map = std::move( data );
        _warpIndex.invalidate();
        _bBrushIndexStale = SW_TRUE;
        _nameBuffer       = _map._name.c_str();
        _mapInput.readSize( _map );
        _mapInput.readSpawn( _map );
        // 새 맵에 고른 데이터 레이어가 없으면 플래그 레이어로 돌아간다(옛 번호로 다른 레이어를 칠하지 않는다).
        if ( _layer == PaintLayer::Data && isDataLayerSelected() == false )
            fallBackToFlagLayer();
        refreshTileSet();
    }

    bool TileMapViewModel::isDataLayerSelected() const
    {
        return _layer == PaintLayer::Data && _dataLayerIndex >= 0 && static_cast<size_t>( _dataLayerIndex ) < _map._listDataLayer.size();
    }

    void TileMapViewModel::fallBackToFlagLayer()
    {
        _layer          = PaintLayer::Flag;
        _dataLayerIndex = 0;
    }

    void TileMapViewModel::refreshTileSet()
    {
        if ( _map._tileSetPath == _loadedTileSet )
            return;
        _loadedTileSet         = _map._tileSetPath;
        _bBrushIndexStale      = SW_TRUE;
        _tileSetBuffer         = _map._tileSetPath.c_str();
        _tileSet               = TileSetAsset{};
        _brush._tileBrushIndex = 0;
        if ( _map._tileSetPath.empty() )
            return;
        // 팔레트는 런타임과 같은 공유 캐시의 한 벌을 사본으로 받는다.
        const shared_ptr<const TileSetAsset> pTileSet = SharedAssetCache<TileSetAsset>::load( _map._tileSetPath ).snapshot();
        if ( pTileSet != nullptr )
            _tileSet = *pTileSet;
        else
            _status = SW_LOCKEYFORMAT( "EditorTileMap", "TileSetReadFailed", TextArgumentList().addText( "path", _map._tileSetPath ) );
    }

    const vector<uint16>& TileMapViewModel::refreshBrushIndices()
    {
        if ( _bBrushIndexStale )
        {
            (void)_map.mapTileCells( _tileSet, _listBrushIndex ); // 모르는 브러시는 빈 셀로 보인다 — 읽을 때 이미 알렸다
            _bBrushIndexStale = SW_FALSE;
        }
        return _listBrushIndex;
    }

    bool TileMapViewModel::paintEdgeWarp( int32 edge )
    {
        return getEditRecorder().edit( "Paint Tile Map Edge", [&]
        {
            const bool bInvalidEdgeTarget = edge < 0 || edge >= kEdgeCount || _arrEdgePreset[edge]._target.empty();
            if ( bInvalidEdgeTarget )
                return false;

            const TileWarpTarget& preset                   = _arrEdgePreset[edge];
            const int32           lastX                    = _map._width - 1;
            const int32           lastY                    = _map._height - 1;
            const int2            arrCorner[kEdgeCount][2] = {
                {    int2{ 0, 0 },     int2{ lastX, 0 }},
                {int2{ lastX, 0 }, int2{ lastX, lastY }},
                {int2{ 0, lastY }, int2{ lastX, lastY }},
                {    int2{ 0, 0 },     int2{ 0, lastY }},
            };
            vector<int2> listEdgeCell;
            TileMapViewModel::collectRectCells( arrCorner[edge][0], arrCorner[edge][1], _map._width, _map._height, listEdgeCell );
            return paintWarpCells( listEdgeCell, preset, false );
        } );
    }

    bool TileMapViewModel::paintWarpCells( const vector<int2>& listCell, const TileWarpTarget& target, bool bErase )
    {
        // 빈 대상은 같은 맵 워프다(`TileWarpParams::_targetMap`). 대상이 비었다고 지우면 집어 온 같은 맵 워프를 칠할 때 도리어 지워졌다.
        if ( bErase )
        {
            unordered_set<size_t> uniqueErasedCell;
            for ( const int2& cell : listCell )
            {
                if ( isInBounds( cell._x, cell._y ) )
                    uniqueErasedCell.insert( getIndexOf( cell._x, cell._y ) );
            }
            const bool bRemoved = VectorUtil::removeIf( _map._listWarp, [this, &uniqueErasedCell]( const TileMapData::Warp& warp )
            { return isInBounds( warp._tileX, warp._tileY ) && uniqueErasedCell.count( getIndexOf( warp._tileX, warp._tileY ) ) > 0; } ) > 0;
            if ( bRemoved )
                _warpIndex.invalidate(); // 뒤 워프의 번호가 당겨진다
            return bRemoved;
        }
        AssetRef<TileMapData> targetMap;
        if ( targetMap.assign( target._target ) == false )
            return false; // 타일맵이 아니다(오류는 `assign` 이 남긴다). 빈 대상으로 칠하면 같은 맵 워프가 된다
        vector<uint8>& listWalkable = _map.getFlagLayer( TileFlagLayer::Walkable );
        bool           bEdited      = false;
        for ( const int2& cell : listCell )
        {
            if ( isInBounds( cell._x, cell._y ) == false )
                continue;
            const size_t tileIndex         = getIndexOf( cell._x, cell._y );
            bEdited                        = listWalkable[tileIndex] == 0 || bEdited;
            listWalkable[tileIndex]        = 1;
            bool               bCreated    = false;
            TileMapData::Warp& warp        = _warpIndex.getOrCreate( _map._listWarp, cell, bCreated );
            const bool         bSameTarget = bCreated == false && warp._targetMap == targetMap && warp._targetTileX == target._tileX && warp._targetTileY == target._tileY;
            if ( bSameTarget )
                continue;
            warp._targetMap   = targetMap;
            warp._targetTileX = target._tileX;
            warp._targetTileY = target._tileY;
            bEdited           = true;
        }
        return bEdited;
    }

    int32 TileMapViewModel::getPaintLayerIndex() const
    {
        if ( _layer == PaintLayer::Flag )
            return kFixedPaintLayerCount + static_cast<int32>( _flagLayer );
        if ( _layer == PaintLayer::Data )
            return kFixedPaintLayerCount + static_cast<int32>( kTileFlagLayerCount ) + _dataLayerIndex;
        return static_cast<int32>( _layer );
    }

    void TileMapViewModel::selectPaintLayer( int32 layerIndex )
    {
        if ( layerIndex < kFixedPaintLayerCount )
        {
            _layer = static_cast<PaintLayer>( layerIndex );
            return;
        }
        const int32 flagIndex = layerIndex - kFixedPaintLayerCount;
        if ( flagIndex < static_cast<int32>( kTileFlagLayerCount ) )
        {
            _layer     = PaintLayer::Flag;
            _flagLayer = static_cast<TileFlagLayer>( flagIndex );
            return;
        }
        _layer          = PaintLayer::Data;
        _dataLayerIndex = flagIndex - static_cast<int32>( kTileFlagLayerCount );
    }

    void TileMapViewModel::collectPaintLayerNames( vector<const utf8*>& outListName ) const
    {
        // 목록은 Visual · Warp · Tile 다음에 플래그 레이어 테이블 순서, 그 뒤에 맵의 데이터 레이어 순서다. 순번 ↔ 레이어는 getPaintLayerIndex / selectPaintLayer 가 정한다.
        outListName.clear();
        for ( const LayerOps::Row& row : LayerOps::getRows() )
        {
            if ( row._pFixedName != nullptr )
                outListName.push_back( row._pFixedName );
        }
        for ( const TileFlagLayer layer : EnumRange<TileFlagLayer>{} )
        {
            outListName.push_back( EnumNameCache::getEnumName( layer ) );
        }
        for ( const TileMapData::DataLayer& dataLayer : _map._listDataLayer )
        {
            outListName.push_back( dataLayer._name.c_str() );
        }
    }

    void TileMapViewModel::MapInput::readSize( const TileMapData& map )
    {
        _width  = map._width;
        _height = map._height;
    }

    void TileMapViewModel::MapInput::readSpawn( const TileMapData& map )
    {
        _spawnX = map._spawnX;
        _spawnY = map._spawnY;
    }

    TileMapViewModel::ToolStroke::ToolStroke()
        : _listCell{}
        , _lastPaintCell{}
        , _dragStartCell{}
        , _tool{ PaintTool::Brush }
        , _bStrokeActive{ SW_FALSE }
        , _bDragActive{ SW_FALSE }
        , _bAwaitRelease{ SW_FALSE }
    {
    }

    void TileMapViewModel::ToolStroke::setTool( PaintTool tool )
    {
        if ( tool == _tool )
            return;
        _tool          = tool;
        _bStrokeActive = SW_FALSE;
        _bDragActive   = SW_FALSE;
    }

    bool TileMapViewModel::ToolStroke::tryGetDragStart( int2& outCell ) const
    {
        if ( _bDragActive == SW_FALSE )
            return false;
        outCell = _dragStartCell;
        return true;
    }

    TileMapViewModel::ToolStroke::Action TileMapViewModel::ToolStroke::update( const ToolInput& input, const int2& mapSize, bool bHoverInMap )
    {
        // 스포이트로 집은 버튼을 놓기 전까지 칠하지 않는다 - 끌면 집은 값으로 지나간 칸을 덮어썼다(유니티 Tile Palette 의 Picker 는 놓을 때 끝난다).
        if ( _bAwaitRelease == SW_TRUE )
        {
            _bAwaitRelease = input._bButtonDown ? SW_TRUE : SW_FALSE;
            return Action::None;
        }

        const int2& hoverCell = input._hoverCell;
        switch ( _tool )
        {
            case PaintTool::Brush:
            {
                // 한 프레임에 마우스가 여러 셀을 지나가도 끊기지 않게 지난 프레임에 칠한 셀에서 이번 셀까지 선분으로 칠한다.
                if ( input._bPainting )
                {
                    collectLineCells( _bStrokeActive == SW_TRUE ? _lastPaintCell : hoverCell, hoverCell, _listCell );
                    _lastPaintCell = hoverCell;
                }
                _bStrokeActive = input._bPainting ? SW_TRUE : SW_FALSE;
                return input._bPainting ? Action::PaintCells : Action::None;
            }
            case PaintTool::Rect:
            case PaintTool::Line:
            {
                if ( input._bClicked )
                {
                    _dragStartCell = hoverCell;
                    _bDragActive   = SW_TRUE;
                }
                if ( _bDragActive == SW_FALSE || input._bButtonDown )
                    return Action::None;
                _bDragActive = SW_FALSE;
                if ( _tool == PaintTool::Rect )
                    collectRectCells( _dragStartCell, hoverCell, mapSize._x, mapSize._y, _listCell );
                else
                    collectLineCells( _dragStartCell, hoverCell, _listCell );
                return Action::PaintCells;
            }
            case PaintTool::Fill:
            {
                return input._bClicked && bHoverInMap ? Action::Fill : Action::None;
            }
            case PaintTool::Picker:
            {
                if ( input._bClicked == false || bHoverInMap == false )
                    return Action::None;
                setTool( PaintTool::Brush ); // 유니티 Tile Palette 처럼 집은 뒤에는 칠한다
                _bAwaitRelease = input._bButtonDown ? SW_TRUE : SW_FALSE;
                return Action::Pick;
            }
        }
        return Action::None;
    }

    TileMapViewModel::WarpCellIndex::WarpCellIndex()
        : _mapWarpIndex{}
        , _bStale{ SW_TRUE }
    {
    }

    void TileMapViewModel::WarpCellIndex::refresh( const vector<TileMapData::Warp>& listWarp ) const
    {
        if ( _bStale == SW_FALSE )
            return;
        _mapWarpIndex.clear();
        _mapWarpIndex.reserve( listWarp.size() );
        for ( size_t warpIndex = 0; warpIndex < listWarp.size(); ++warpIndex )
        {
            const TileMapData::Warp& warp = listWarp[warpIndex];
            _mapWarpIndex.emplace( MathUtil::packInt32Pair( warp._tileY, warp._tileX ), static_cast<uint32>( warpIndex ) ); // 같은 셀이 둘이면 앞 것
        }
        _bStale = SW_FALSE;
    }

    const TileMapData::Warp* TileMapViewModel::WarpCellIndex::find( const vector<TileMapData::Warp>& listWarp, int32 x, int32 y ) const
    {
        refresh( listWarp );
        const auto found = _mapWarpIndex.find( MathUtil::packInt32Pair( y, x ) );
        return found != _mapWarpIndex.end() ? &listWarp[found->second] : nullptr;
    }

    TileMapData::Warp& TileMapViewModel::WarpCellIndex::getOrCreate( vector<TileMapData::Warp>& listWarp, const int2& cell, bool& outbCreated )
    {
        refresh( listWarp );
        const auto [entry, bInserted] = _mapWarpIndex.emplace( MathUtil::packInt32Pair( cell._y, cell._x ), static_cast<uint32>( listWarp.size() ) );
        outbCreated                   = bInserted;
        if ( bInserted )
        {
            TileMapData::Warp warp{};
            warp._tileX = cell._x;
            warp._tileY = cell._y;
            listWarp.push_back( std::move( warp ) );
        }
        return listWarp[entry->second];
    }

    string TileMapViewModel::describeCell( int32 x, int32 y ) const
    {
        if ( isInBounds( x, y ) == false )
            return {};
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "%#, %#", x, y );
        LayerOps::getRow( _layer )._appendCellValue( *this, x, y, resultBuilder );
        return resultBuilder.toString();
    }

    TileMapViewModel::CellSwatch TileMapViewModel::findCellSwatch( int32 x, int32 y ) const
    {
        return LayerOps::getRow( _layer )._findSwatch( *this, x, y );
    }

    bool TileMapViewModel::isInBounds( int32 x, int32 y ) const
    {
        return 0 <= x && x < _map._width && 0 <= y && y < _map._height;
    }

    size_t TileMapViewModel::getIndexOf( int32 x, int32 y ) const
    {
        // 곱셈을 size_t 로 한다(Engine 의 TileMap::getIndexOf 와 같은 이유).
        return static_cast<size_t>( y ) * static_cast<size_t>( _map._width ) + static_cast<size_t>( x );
    }

    const string& TileMapViewModel::getFocusedAssetPath()
    {
        return editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().getFocusedAssetPath();
    }

    bool TileMapViewModel::hasDocumentFile( string_view path )
    {
        return EditorToolAssetCommands::hasToolDocument( path );
    }

    void TileMapViewModel::commitName()
    {
        getEditRecorder().notifyEdited( "Edit Tile Map Name" );
    }

    void TileMapViewModel::collectLineCells( const int2& from, const int2& to, vector<int2>& outListCell )
    {
        outListCell.clear();
        const int32 deltaX = MathUtil::abs( to._x - from._x );
        const int32 deltaY = -MathUtil::abs( to._y - from._y );
        const int32 stepX  = from._x < to._x ? 1 : -1;
        const int32 stepY  = from._y < to._y ? 1 : -1;
        int32       error  = deltaX + deltaY;
        int2        cell   = from;
        for ( ;; )
        {
            outListCell.push_back( cell );
            if ( cell._x == to._x && cell._y == to._y )
                break;
            const int32 doubledError = 2 * error;
            if ( doubledError >= deltaY )
            {
                error += deltaY;
                cell._x += stepX;
            }
            if ( doubledError <= deltaX )
            {
                error += deltaX;
                cell._y += stepY;
            }
        }
    }

    void TileMapViewModel::collectRectCells( const int2& cornerA, const int2& cornerB, int32 width, int32 height, vector<int2>& outListCell )
    {
        outListCell.clear();
        const int32 minX = MathUtil::max( 0, MathUtil::min( cornerA._x, cornerB._x ) );
        const int32 maxX = MathUtil::min( width - 1, MathUtil::max( cornerA._x, cornerB._x ) );
        const int32 minY = MathUtil::max( 0, MathUtil::min( cornerA._y, cornerB._y ) );
        const int32 maxY = MathUtil::min( height - 1, MathUtil::max( cornerA._y, cornerB._y ) );
        for ( int32 cellY = minY; cellY <= maxY; ++cellY )
        {
            for ( int32 cellX = minX; cellX <= maxX; ++cellX )
            {
                outListCell.push_back( int2{ cellX, cellY } );
            }
        }
    }

    void TileMapViewModel::collectFloodFillCells( const vector<uint64>& listCellValue, int32 width, int32 height, const int2& start,
                                                  vector<int2>& outListCell )
    {
        outListCell.clear();
        const size_t cellCount           = static_cast<size_t>( MathUtil::max( 0, width ) ) * static_cast<size_t>( MathUtil::max( 0, height ) );
        const bool   bInvalidFillRequest = start._x < 0 || start._y < 0 || start._x >= width || start._y >= height || listCellValue.size() != cellCount;
        if ( bInvalidFillRequest )
            return;

        auto getIndexOf = [width]( int32 x, int32 y )
        { return static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x ); };

        const uint64  target = listCellValue[getIndexOf( start._x, start._y )];
        vector<uint8> listVisited( cellCount, 0 );
        listVisited[getIndexOf( start._x, start._y )] = 1;
        outListCell.push_back( start );
        // 결과 목록이 곧 큐다 — 앞에서부터 읽으며 이웃을 뒤에 붙인다(너비 우선).
        for ( size_t readIndex = 0; readIndex < outListCell.size(); ++readIndex )
        {
            const int2 cell          = outListCell[readIndex];
            const int2 arrNeighbor[] = {
                int2{cell._x - 1,     cell._y},
                int2{cell._x + 1,     cell._y},
                int2{    cell._x, cell._y - 1},
                int2{    cell._x, cell._y + 1}
            };
            for ( const int2& neighbor : arrNeighbor )
            {
                const bool bNeighborOutOfBounds = neighbor._x < 0 || neighbor._y < 0 || neighbor._x >= width || neighbor._y >= height;
                if ( bNeighborOutOfBounds )
                    continue;
                const size_t neighborIndex = getIndexOf( neighbor._x, neighbor._y );
                if ( listVisited[neighborIndex] != 0 || listCellValue[neighborIndex] != target )
                    continue;
                listVisited[neighborIndex] = 1;
                outListCell.push_back( neighbor );
            }
        }
    }

    int2 TileMapViewModel::findCellAt( float32 localX, float32 localY, float32 cellSize )
    {
        if ( cellSize <= 0.0f )
            return int2{ constant::InvalidIndex::kInt32, constant::InvalidIndex::kInt32 };
        return int2{ GridTopology::floorToCoordinate( localX / cellSize ), GridTopology::floorToCoordinate( localY / cellSize ) };
    }

    TileMapViewModel::CellRange TileMapViewModel::computeVisibleCells( const float2& pan, const float2& canvasSize, float32 cellSize, int32 width, int32 height )
    {
        if ( cellSize <= 0.0f )
            return CellRange{};
        CellRange range{};
        range._min._x = MathUtil::floorToIntClamped<int32>( -pan._x / cellSize, 0, width );
        range._min._y = MathUtil::floorToIntClamped<int32>( -pan._y / cellSize, 0, height );
        range._max._x = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( ( canvasSize._x - pan._x ) / cellSize ), range._min._x, width );
        range._max._y = MathUtil::roundToIntClamped<int32>( MathUtil::ceil( ( canvasSize._y - pan._y ) / cellSize ), range._min._y, height );
        return range;
    }
} // namespace sw::editor
