/**
 * @file TileMapViewModel.h
 * @brief 타일맵 페인터의 모델 — 편집 중인 맵 · 타일셋, 고른 레이어 · 도구 · 브러시 값, 칠하기 · 채우기 · 스포이트 · 엣지 워프, 읽기 · 쓰기 · 되돌리기 글. ImGui 를 모릅니다.
 * @details 패널(`TileMapPanel`)은 그리기 · 캔버스 보기(확대 · 이동) · 입력 읽기만 하고, 상태와 명령은 모두 이것이 든다 — 인스펙터 `Model/` 과 같은 선이다
 *          (유니티 Tile Palette 창이 Tilemap 데이터와 브러시를 따로 두는 것과 같다). 편집한 명령은 true 를 반환하고 스스로 되돌리기 이름으로 알린다(문서 패널의 창구 — 감사 E-16).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"

#include "Engine/World/TileMap/TileMapData.h"
#include "Engine/World/TileMap/TileSetAsset.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;

    /** @brief 캔버스를 눌렀을 때 하는 일입니다. 유니티의 Tile Palette 도구에 해당합니다. */
    ENUM()
    enum class TileMapPaintTool : uint8
    {
        Brush = 0, ///< 누르고 드래그한 셀마다 칠한다
        Rect,      ///< 드래그한 사각형을 놓을 때 칠한다
        Fill,      ///< 누른 셀과 같은 값으로 연결된 셀을 모두 칠한다
        Picker,    ///< 누른 셀의 값을 칠할 값으로 가져오고 Brush 로 돌아간다
        Line,      ///< 끌어 그은 선분을 놓을 때 칠한다(Godot 타일맵의 Line)
    };

    /**
     * @class TileMapCanvasView
     * @brief 칠하는 캔버스의 보기입니다. 격자까지의 거리와 확대를 들고 휠 · 끌기를 받습니다(유니티 씬 뷰 2D). 패널이 듭니다.
     */
    class TileMapCanvasView
    {
    public:
        /** @brief 확대 1 의 칸 한 변(96 DPI px)입니다. */
        static constexpr float32 kBaseCellSize = 18.0f;
        /** @brief 확대 범위입니다. */
        static constexpr float32 kMinZoom = 0.25f;
        static constexpr float32 kMaxZoom = 4.0f;
        /** @brief 휠 한 칸에 확대가 늘거나 주는 비율입니다. */
        static constexpr float32 kWheelZoomStep = 0.1f;
        /** @brief 캔버스 왼쪽 위와 격자 사이의 처음 여백(px)입니다. */
        static constexpr float32 kMargin = 4.0f;

        /** @brief 처음 보기(확대 1, 여백만큼 떨어진 격자)로 만듭니다. */
        TileMapCanvasView();

        /** @brief 처음 보기로 되돌립니다. */
        void reset();
        /** @brief 휠 @p wheel 만큼 확대합니다. 캔버스 안 위치 @p pointer 아래의 격자 자리는 그대로 남습니다. */
        void applyWheel( float32 wheel, const float2& pointer );
        /** @brief 격자를 @p delta 만큼 옮깁니다. */
        void applyDrag( const float2& delta );

        const float2& getPan() const { return _pan; }
        float32       getZoom() const { return _zoom; }
        /** @brief 화면 배율 @p dpiScale 에서 칸 한 변(px)입니다. */
        float32 computeCellSize( float32 dpiScale ) const { return kBaseCellSize * dpiScale * _zoom; }

    private:
        float2  _pan;  ///< 캔버스 왼쪽 위에서 격자 왼쪽 위까지의 거리(px)
        float32 _zoom; ///< 칸 크기 배율
    };

    /**
     * @class TileMapViewModel
     * @brief 타일맵 페인터의 상태와 명령입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class TileMapViewModel final : public EditorDocumentModel<TileMapData>
    {
    public:
        /**
         * @struct ToolInput
         * @brief 캔버스에서 이번 프레임에 읽은 왼쪽 버튼 입력입니다. 패널이 ImGui 에서 읽어 넘깁니다.
         */
        struct ToolInput
        {
            int2 _hoverCell{};          ///< 커서 아래 셀(맵 밖일 수 있다)
            bool _bClicked{ false };    ///< 캔버스 위에서 이번 프레임에 눌렀다
            bool _bPainting{ false };   ///< 캔버스를 누른 채 끌고 있다(Brush 도구)
            bool _bButtonDown{ false }; ///< 왼쪽 버튼이 눌려 있다(Rect 도구가 놓은 때를 본다)
        };

        /** @brief 격자 칸의 범위입니다. `_min` 은 포함, `_max` 는 미포함이고 비었으면 어느 한 축에서 `_min == _max` 입니다. */
        struct CellRange
        {
            int2 _min{};
            int2 _max{};
        };

        /** @brief 캔버스 칸 하나를 채울 색의 뜻입니다. 테마 색은 창이 고릅니다. */
        struct CellSwatch
        {
            optional<Color> _color{};        ///< 맵 · 플래그 표가 정한 색
            bool            _bData{ false }; ///< 데이터가 있는 칸(창의 강조색). 둘 다 아니면 빈 칸이다
        };

        REFLECT_BODY( DevReflect );
        /** @brief 작업 공간이 포커스한 에셋 경로입니다(비면 없음). 창이 작업 공간 헤더를 보지 않게 여기서 읽는다(MVVM 계약). 에디터가 서 있을 때만 부른다. */
        static const string& getFocusedAssetPath();
        /** @brief @p path(에셋 경로 또는 디스크 경로)에 도구 문서 파일이 있으면 true 입니다 — 읽기(`EditorToolAssetCommands::loadToolDocument`)와 같은 해석이다. */
        [[nodiscard]] static bool hasDocumentFile( string_view path );

        /** @brief 현재 브러시가 쓰는 레이어 종류입니다. 플래그 레이어는 `getFlagLayer` 가 고릅니다. */
        ENUM()
        enum class PaintLayer : uint8
        {
            Visual = 0,
            Warp,
            Tile,
            Flag,
            Data, ///< 맵 데이터가 정한 정수 데이터 레이어(`TileMapData::DataLayer`). `getDataLayerIndex` 가 고른다
            Count
        };
        /** @brief 레이어 목록에서 플래그 레이어보다 앞에 오는 항목 수입니다(열거에서 `Flag` 앞의 것). */
        static constexpr int32 kFixedPaintLayerCount = static_cast<int32>( PaintLayer::Flag );

        /** @brief 캔버스를 눌렀을 때 하는 일입니다(`TileMapPaintTool`). */
        using PaintTool = TileMapPaintTool;

        /** @brief 워프가 가리키는 대상 맵과 대상 셀 입력칸입니다. 워프 붓 하나와 엣지 프리셋(N · E · S · W)마다 한 벌씩 든다. */
        struct TileWarpTarget
        {
            string _target{};
            int32  _tileX{ 1 };
            int32  _tileY{ 1 };
        };
        static constexpr int32 kEdgeCount = 4;
        /** @brief 새 맵의 한 변 칸 수입니다. */
        static constexpr int32 kNewMapSide = 8;

        /** @brief 에디터 설정의 기본 맵 · 워프 대상을 채우고 8x8 빈 맵으로 시작합니다. */
        TileMapViewModel();

        // ------------------------------------------------------------------------------
        // 1) 읽기 · 쓰기 · 되돌리기 글
        // ------------------------------------------------------------------------------
        // 문서 읽기는 기반의 `loadDocument` 다. 타일맵 XML 을 읽어 내용을 채우고 경로 칸을 그 경로로 둔다. 경로나 파일이 없으면 새 맵(`Missing`)이라 앞 문서의 내용이 남지 않는다.
        /** @brief 경로 칸의 Resource 상대 경로로 TileMap XML 을 쓰고 결과를 상태 줄에 남깁니다. 성공하면 true 입니다(dirty 해제 · 되돌리기 기준은 패널이 한다). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );
        /** @brief 되돌리기 기록용 맵 글(이름 칸 포함)입니다. */
        string captureText() const;
        /** @brief 되돌리기 기록 글로 맵을 되돌립니다. 읽지 못하면 맵을 그대로 두고 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );

        // ------------------------------------------------------------------------------
        // 2) 편집 명령 — 바꿨으면 true 이고 모델이 정한 되돌리기 이름으로 알린다(감사 E-16)
        // ------------------------------------------------------------------------------
        /** @brief 크기 칸(`editInputWidth` · `editInputHeight`)대로 맵 크기를 바꿉니다. 겹치는 칸의 내용은 남습니다. 범위를 넘으면 상태 줄에 알리고 false 입니다. */
        bool applyInputSize();
        /** @brief 스폰 칸(`editInputSpawnX` · `editInputSpawnY`)을 맵의 스폰으로 둡니다. 맵 밖이면 칸을 되돌리고 상태 줄에 알리며 false 입니다(읽기가 거절하는 맵을 만들지 않는다). */
        bool applyInputSpawn();
        /** @brief 이번 프레임의 캔버스 입력을 현재 도구로 처리합니다. 셀을 하나라도 칠했으면 true 입니다. */
        bool applyToolInput( const ToolInput& input );
        /** @brief 가장자리(@p edge: 0 N, 1 E, 2 S, 3 W) 셀 전부에 그 프리셋의 워프를 찍습니다. 대상이 비었거나 바뀐 칸이 없으면 false 입니다. */
        bool paintEdgeWarp( int32 edge );
        /** @brief 데이터 레이어를 더하고 고릅니다. 빈 이름 · 겹치는 이름은 맵이 거절하고 상태 줄에 알립니다. */
        bool addDataLayer( string_view name, int32 defaultValue );
        /** @brief 고른 데이터 레이어를 지웁니다. 데이터 레이어를 고르지 않았으면 false 입니다. 남은 것이 없으면 플래그 레이어로 돌아갑니다. */
        bool removeSelectedDataLayer();
        /** @brief 타일셋 칸의 경로를 맵의 타일셋으로 둡니다. 경로가 그대로이거나 읽지 못하면 맵을 그대로 두고 false 입니다(읽지 못한 경로를 맵에 저장하지 않는다). */
        bool useTileSetInput();

        // ------------------------------------------------------------------------------
        // 3) 레이어 · 도구 · 브러시
        // ------------------------------------------------------------------------------
        /** @brief 레이어 목록에서 현재 레이어의 순번을 반환합니다. Visual, Warp, Tile, 플래그 레이어, 데이터 레이어 순서입니다. */
        int32 getPaintLayerIndex() const;
        /** @brief 레이어 목록의 순번으로 레이어를 선택합니다. */
        void selectPaintLayer( int32 layerIndex );
        /** @brief 레이어 콤보에 보일 이름 목록입니다(순번은 `getPaintLayerIndex` 와 같다). */
        void collectPaintLayerNames( vector<const utf8*>& outListName ) const;

        PaintLayer getPaintLayer() const { return _layer; }
        PaintTool  getTool() const { return _stroke.getTool(); }
        /** @brief 도구를 바꿉니다. 끌던 획은 버립니다 — 남겨 두면 돌아왔을 때 옛 칸에서 이어 칠하거나 미리보기가 남습니다. */
        void setTool( PaintTool tool ) { _stroke.setTool( tool ); }
        /** @brief Rect · Line 도구로 누른 채 끌고 있으면 그 시작 셀을 채우고 true 입니다. */
        bool tryGetDragStart( int2& outCell ) const { return _stroke.tryGetDragStart( outCell ); }

        void            setErase( bool bErase ) { _brush._bErase = bErase; }
        bool            isErase() const { return _brush._bErase; }
        int32&          editPaintHeight() { return _brush._height; }
        int32&          editAtlasID() { return _brush._atlasID; }
        float32*        editTint() { return _brush._arrTint; }
        int32&          editPaintDataValue() { return _brush._dataValue; }
        int32&          editBrushIndex() { return _brush._tileBrushIndex; }
        string&         editWarpTarget() { return _brush._warp._target; }
        int32&          editWarpTileX() { return _brush._warp._tileX; }
        int32&          editWarpTileY() { return _brush._warp._tileY; }
        TileWarpTarget& editEdgePreset( int32 edge ) { return _arrEdgePreset[edge]; }

        // ------------------------------------------------------------------------------
        // 4) 입력칸 · 맵 읽기
        // ------------------------------------------------------------------------------
        string&     getMutablePath() { return _pathBuffer; }
        const utf8* getPath() const { return _pathBuffer.c_str(); }
        string&     editName() { return _nameBuffer; }
        /** @brief 이름 칸(`editName`)을 다 고쳤습니다. "Edit Tile Map Name" 으로 알립니다(이름은 칸이 문서이고 저장할 때 맵으로 옮긴다). */
        void    commitName();
        string& editTileSetInput() { return _tileSetBuffer; }
        int32&  editInputWidth() { return _mapInput._width; }
        int32&  editInputHeight() { return _mapInput._height; }
        int32&  editInputSpawnX() { return _mapInput._spawnX; }
        int32&  editInputSpawnY() { return _mapInput._spawnY; }

        const TileMapData&  getMap() const { return _map; }
        const TileSetAsset& getTileSet() const { return _tileSet; }
        /** @brief Tile 레이어 셀의 브러시 번호 + 1 을 맵에서 다시 옮깁니다(모르는 브러시는 0). 그리기 전에 부릅니다. */
        const vector<uint16>& refreshBrushIndices();
        /** @brief 마지막 `refreshBrushIndices` 의 셀별 브러시 번호 + 1 입니다. */
        const vector<uint16>& getBrushIndices() const { return _listBrushIndex; }

        /** @brief 칸의 지금 레이어 값을 한 줄로 만듭니다(캔버스 머리의 커서 정보). 맵 밖이면 빈 글입니다. */
        string describeCell( int32 x, int32 y ) const;
        /** @brief 맵 안 칸 (@p x, @p y) 를 현재 레이어로 볼 때 채울 색입니다(Tile 레이어의 그림은 창이 덧그린다). */
        CellSwatch findCellSwatch( int32 x, int32 y ) const;
        /** @brief 좌표가 맵 범위 안이면 true 입니다. */
        bool isInBounds( int32 x, int32 y ) const;
        /** @brief (x, y)의 1차원 인덱스를 반환합니다. */
        size_t getIndexOf( int32 x, int32 y ) const;

        /** @brief 현재 선택한 플래그 레이어에서 켜진 셀 수를 반환합니다. 플래그 레이어가 아니면 0 입니다. */
        uint32 countSelectedFlagCells() const;
        /** @brief 모든 데이터 레이어에서 기본값과 다른 칸 수의 합을 반환합니다. 고른 레이어와 상관없습니다. */
        uint32 countDataCells() const;

        // ------------------------------------------------------------------------------
        // 셀 판단 — 칠하기 획 하나를 셀로 바꾼다(2D 도구 `TileMapPanel` · `SpriteClipPanel` 이 함께 쓴다, 아틀라스 셀은 엔진 `TileGridUtil`)
        // ------------------------------------------------------------------------------
        // 마우스가 눌린 프레임마다 그 위치의 셀 하나만 칠하면, 빠르게 끌 때 한 프레임에 여러 셀을 지나가 그 사이 셀이 빈다.
        // 지난 프레임에 칠한 셀에서 이번 셀까지 선분으로 연결한다(유니티 Tile Palette · 그리기 도구의 획과 같다).
        /** @brief @p from 에서 @p to 까지(두 끝 포함) 브레젠험 선분의 셀을 @p outListCell 에 채웁니다. 이웃한 셀은 x · y 가 1 이하로 다릅니다. */
        static void collectLineCells( const int2& from, const int2& to, vector<int2>& outListCell );
        /** @brief 격자 원점에서 측정한 화면 위치(@p localX, @p localY)가 놓인 셀입니다. 음수 쪽도 내림이라 원점 왼쪽 · 위는 -1 셀입니다. */
        static int2 findCellAt( float32 localX, float32 localY, float32 cellSize );
        /**
         * @brief 격자 원점이 캔버스에서 @p pan 만큼 떨어져 있을 때 @p canvasSize 안에 보이는 칸의 범위입니다(맵 안으로 자른다).
         * @details 맵은 2048 x 2048 까지 된다. 칸마다 사각형 둘을 프레임마다 그리면 드로 리스트가 넘치므로 보이는 칸만 그린다(유니티 씬 뷰 · Godot 타일맵 편집기와 같다).
         */
        static CellRange computeVisibleCells( const float2& pan, const float2& canvasSize, float32 cellSize, int32 width, int32 height );

    private:
        /** @brief 칠할 값입니다. 레이어마다 쓰는 칸이 다르고 스포이트가 셀의 값으로 채웁니다. */
        struct BrushValue
        {
            TileWarpTarget _warp{};
            float32        _arrTint[3]{ 180.0f / 255.0f, 200.0f / 255.0f, 160.0f / 255.0f };
            int32          _height{ 1 };
            int32          _atlasID{ 0 };
            int32          _tileBrushIndex{ 0 }; ///< 칠할 브러시(타일셋 순번)
            int32          _dataValue{ 1 };      ///< 데이터 레이어에 칠할 값(지우기는 그 레이어의 기본값)
            bool           _bErase{ false };
        };

        /** @brief 크기 · 스폰 입력칸입니다. 맵이 바뀌면 맵에서 다시 읽습니다. */
        struct MapInput
        {
            int32 _width{ kNewMapSide };
            int32 _height{ kNewMapSide };
            int32 _spawnX{ 1 };
            int32 _spawnY{ 1 };

            void readSize( const TileMapData& map );
            void readSpawn( const TileMapData& map );
        };

        /**
         * @class ToolStroke
         * @brief 고른 도구와 누른 동안의 진행입니다. 캔버스 입력을 칠할 셀 목록으로 바꾸고, 셀의 값은 모릅니다.
         */
        class ToolStroke
        {
        public:
            /** @brief 이번 프레임의 입력으로 모델이 할 일입니다. */
            ENUM()
            enum class Action : uint8
            {
                None,
                PaintCells, ///< `getCells` 의 셀을 칠한다
                Fill,       ///< 커서 아래 셀에서 이어진 영역을 칠한다
                Pick,       ///< 커서 아래 셀의 값을 집는다
            };

            ToolStroke();

            PaintTool getTool() const { return _tool; }
            void      setTool( PaintTool tool );
            bool      tryGetDragStart( int2& outCell ) const;
            /** @brief 입력을 지금 도구로 처리합니다. @p mapSize 는 맵의 칸 수, @p bHoverInMap 은 커서 아래 셀이 맵 안인지입니다. */
            Action update( const ToolInput& input, const int2& mapSize, bool bHoverInMap );

            const vector<int2>& getCells() const { return _listCell; }
            /** @brief 채우기가 이어진 영역의 셀을 적는 목록입니다. */
            vector<int2>& editCells() { return _listCell; }

        private:
            vector<int2> _listCell;      ///< 이번 프레임에 칠할 셀. 멤버로 두어 프레임마다 할당하지 않는다
            int2         _lastPaintCell; ///< 지난 프레임에 칠한 셀. `_bStrokeActive` 일 때만 의미가 있다
            int2         _dragStartCell; ///< Rect · Line 도구로 누른 셀. `_bDragActive` 일 때만 의미가 있다
            PaintTool    _tool;
            uint8        _bStrokeActive : 1; ///< 지난 프레임에 칠하고 있었다. 이번 프레임은 `_lastPaintCell` 에서 이어서 칠한다
            uint8        _bDragActive   : 1; ///< Rect · Line 도구로 누른 채 드래그하고 있다
            uint8        _bAwaitRelease : 1; ///< 스포이트로 집은 버튼을 아직 놓지 않았다 — 놓을 때까지 칠하지 않는다
        };

        /**
         * @class WarpCellIndex
         * @brief 셀 → 워프 번호 색인입니다. 셀마다 워프 목록을 훑지 않게 합니다. 목록은 맵의 것이라 부를 때마다 같은 목록을 받습니다.
         */
        class WarpCellIndex
        {
        public:
            WarpCellIndex();

            /** @brief 목록의 셀 · 순서가 바뀌었습니다(맵 교체 · 크기 변경 · 워프 빼기). 다음에 찾을 때 다시 짓습니다. */
            void invalidate() { _bStale = SW_TRUE; }
            /** @brief 칸의 워프입니다(같은 칸이 둘이면 앞 것). 없으면 nullptr 이고, 반환값은 다음 편집까지만 유효합니다. */
            const TileMapData::Warp* find( const vector<TileMapData::Warp>& listWarp, int32 x, int32 y ) const;
            /** @brief 칸의 워프를 찾고 없으면 목록 끝에 만듭니다(색인도 함께 맞춘다). 만들었으면 @p outbCreated 가 true 입니다. */
            TileMapData::Warp& getOrCreate( vector<TileMapData::Warp>& listWarp, const int2& cell, bool& outbCreated );

        private:
            void refresh( const vector<TileMapData::Warp>& listWarp ) const;

        private:
            mutable unordered_map<uint64, uint32> _mapWarpIndex; ///< 셀(`packInt32Pair( y, x )`) → 목록 번호
            mutable uint8                         _bStale : 1;   ///< 찾을 때 다시 짓는 캐시라 const 에서도 바꾼다
        };

        /** @brief 칸 (@p x, @p y) 의 워프입니다(`WarpCellIndex::find`). */
        const TileMapData::Warp* findWarpAt( int32 x, int32 y ) const { return _warpIndex.find( _map._listWarp, x, y ); }
        /** @brief @p cornerA 와 @p cornerB 를 마주 보는 모서리로 한 사각형(두 끝 포함)의 셀 가운데 맵 안의 것을 행 우선으로 채웁니다. */
        FUNCTION( TestCallable )
        static void collectRectCells( const int2& cornerA, const int2& cornerB, int32 width, int32 height, vector<int2>& outListCell );
        /**
         * @brief @p start 와 값이 같고 상하좌우로 연결된 셀을 모두 채웁니다(채우기 도구 — 유니티 Tile Palette 의 Fill).
         * @param listCellValue 셀마다 비교할 값(행 우선, 크기 = width x height). 레이어마다 무엇을 같다고 볼지는 부르는 쪽이 정한다
         * @details @p start 가 맵 밖이면 비웁니다. 재귀하지 않으므로 큰 맵에서도 스택이 넘치지 않는다.
         */
        FUNCTION( TestCallable )
        static void collectFloodFillCells( const vector<uint64>& listCellValue, int32 width, int32 height, const int2& start, vector<int2>& outListCell );

    private:
        /** @brief 레이어마다의 칠하기 · 읽기 줄 표입니다(`.cpp`). */
        struct LayerOps;

        expected<ReadResult, string> readDocument( string_view path, TileMapData& outStaged, string& outStatus ) const override;
        /** @brief 읽은 맵(새 맵이면 빈 맵)을 받고, 읽은 파일이면 경로 칸을 그 경로로 둡니다. */
        void applyDocument( string_view path, TileMapData&& staged, ReadResult result ) noexcept override;
        /** @brief 맵 크기를 바꿉니다. 겹치는 칸 · 안에 남는 워프를 지키고 스폰을 맵 안으로 옮깁니다(유니티 · Godot 의 맵 크기 바꾸기와 같다). 범위를 넘거나 크기가 그대로면 false 입니다. */
        bool resize( int32 width, int32 height );
        /** @brief 새 맵(`kNewMapSide`, 이름 "Untitled")입니다. */
        static TileMapData makeNewMap();
        TileMapData        captureMapData() const;
        void               applyMapData( TileMapData data );
        /** @brief 맵이 가리키는 타일셋을 읽습니다. 이미 그 경로를 읽었으면 다시 읽지 않습니다. 읽지 못하면 상태 줄에 알립니다. */
        void refreshTileSet();
        /** @brief 획의 셀(`ToolStroke::getCells`)을 모두 칠합니다. 하나라도 칠했으면 true 입니다. */
        bool paintStrokeCells();
        /** @brief 현재 레이어에서 셀마다 비교할 값을 채웁니다. 채우기 도구가 씁니다. */
        void collectCellValues( vector<uint64>& outListValue );
        /** @brief 셀의 값을 칠할 값으로 가져옵니다(스포이트). */
        void pickCell( int32 x, int32 y );
        /**
         * @brief 셀 @p listCell 에 워프를 찍고 걸을 수 있게 하거나(@p bErase 면) 그 셀의 워프를 뺍니다. 이미 있으면 그 자리에서 고쳐 순서와 짝 id(`_pairID`)를 지킵니다. 바뀐 것이 없으면 false 입니다.
         * @details 셀마다 워프 목록을 훑으면 칸 수 × 워프 수라(512² 채우기에서 약 3.4e10) 셀 색인으로 찾고, 빼기는 목록을 한 번 거른다.
         */
        bool paintWarpCells( const vector<int2>& listCell, const TileWarpTarget& target, bool bErase );
        /** @brief 데이터 레이어를 골랐고 그 번호가 맵의 데이터 레이어 안이면 true 입니다. */
        bool isDataLayerSelected() const;
        /** @brief 고른 데이터 레이어가 사라졌을 때 플래그 레이어로 돌아갑니다. */
        void fallBackToFlagLayer();

    private:
        string         _pathBuffer; ///< 경로 입력칸이자 저장 자리. 고정 버퍼면 긴 경로가 잘려 다른 자리에 저장되므로 길이 상한이 없는 `string` 이다
        string         _nameBuffer; ///< 맵 이름 입력칸. 저장할 때 맵으로 옮긴다
        TileWarpTarget _arrEdgePreset[kEdgeCount];
        TileMapData    _map;            ///< 편집 중인 맵(파일 스키마 그대로). 이름은 `_nameBuffer` 가 보관하고 저장할 때 옮긴다.
        string         _tileSetBuffer;  ///< Tile 레이어의 타일셋 경로 입력란
        TileSetAsset   _tileSet;        ///< 읽은 타일셋
        string         _loadedTileSet;  ///< `_tileSet` 을 읽은 경로. 읽기에 실패한 경로도 기록해서 같은 실패를 반복하지 않는다
        vector<uint16> _listBrushIndex; ///< 맵에서 옮겨 둔 셀별 브러시 번호 + 1(`_bBrushIndexStale` 일 때만 다시 옮긴다)
        vector<uint64> _listCellValue;  ///< 채우기 도구가 비교할 셀 값. 멤버로 두어 누를 때마다 할당하지 않는다
        BrushValue     _brush;
        MapInput       _mapInput;
        ToolStroke     _stroke;
        WarpCellIndex  _warpIndex; ///< `_map._listWarp` 의 색인. 목록을 바꾸는 곳이 `invalidate` 를 부른다
        PROPERTY( NoSave )
        int32         _dataLayerIndex; ///< 칠할 데이터 레이어(`_map._listDataLayer` 번호). `_layer == Data` 일 때만 의미가 있다
        PaintLayer    _layer;
        TileFlagLayer _flagLayer;
        uint8         _bBrushIndexStale : 1; ///< 맵 교체 · 크기 변경 · 타일 칠하기 · 타일셋 교체 뒤 `_listBrushIndex` 를 다시 옮겨야 한다
    };
} // namespace sw::editor
