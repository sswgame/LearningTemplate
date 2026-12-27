#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Panels/Asset/TileMap/Model/TileMapViewModel.h"

#include "Engine/World/TileMap/TileGridUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestTileMapViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct TileMapViewModelTestUtil
    {
        static TileMapToolInput makeBrushInput( int32 x, int32 y )
        {
            TileMapToolInput input;
            input._hoverCell   = int2{ x, y };
            input._bPainting   = true;
            input._bButtonDown = true;
            return input;
        }

        /** @brief 걷기 플래그가 지금 켜져 있는 칸인지 봅니다. */
        static bool isWalkable( const TileMapViewModel& document, int32 x, int32 y )
        {
            const size_t index = static_cast<size_t>( y ) * static_cast<size_t>( document.getMap()._width ) + static_cast<size_t>( x );
            return document.getMap().getFlagLayer( TileFlagLayer::Walkable )[index] != 0;
        }

        static void selectLayer( TileMapViewModel& document, TileMapViewModel::PaintLayer layer ) { document.selectPaintLayer( static_cast<int32>( layer ) ); }
    };
    using Util = TileMapViewModelTestUtil;
} // namespace

// ---------------------------------------------------------------------- 칠하는 칸 계산

SW_TEST_CASE( TileMapViewModelCellTest, LineVisitsEveryCellBetweenTheEnds )
{
    vector<int2> listCell;
    TileMapViewModel::collectLineCells( int2{ 2, 2 }, int2{ 2, 2 }, listCell );
    SW_EXPECT_EQUAL( size_t{ 1 }, listCell.size() );

    TileMapViewModel::collectLineCells( int2{ 0, 0 }, int2{ 3, 0 }, listCell );
    SW_EXPECT_EQUAL( size_t{ 4 }, listCell.size() );

    TileMapViewModel::collectLineCells( int2{ 3, 3 }, int2{ 0, 0 }, listCell );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listCell.size() );
    SW_EXPECT_EQUAL( 3, listCell[0]._x );
    SW_EXPECT_EQUAL( 0, listCell[3]._y );

    // 이웃한 칸끼리 이어져 구멍이 없다.
    TileMapViewModel::collectLineCells( int2{ -2, 5 }, int2{ 7, -1 }, listCell );
    SW_EXPECT_EQUAL( -2, listCell.front()._x );
    SW_EXPECT_EQUAL( -1, listCell.back()._y );
    for ( size_t index = 1; index < listCell.size(); ++index )
    {
        const int32 stepX = listCell[index]._x - listCell[index - 1]._x;
        const int32 stepY = listCell[index]._y - listCell[index - 1]._y;
        SW_EXPECT_TRUE( -1 <= stepX && stepX <= 1 && -1 <= stepY && stepY <= 1 );
    }
}

SW_TEST_CASE( TileMapViewModelCellTest, RectIsClippedToTheMapAndAcceptsAnyCorners )
{
    vector<int2> listCell;
    TileMapViewModel::collectRectCells( int2{ 2, 2 }, int2{ 1, 1 }, 8, 8, listCell );
    SW_EXPECT_EQUAL( size_t{ 4 }, listCell.size() );
    TileMapViewModel::collectRectCells( int2{ -5, -5 }, int2{ 100, 0 }, 3, 3, listCell );
    SW_EXPECT_EQUAL( size_t{ 3 }, listCell.size() );
    TileMapViewModel::collectRectCells( int2{ 9, 9 }, int2{ 10, 10 }, 3, 3, listCell );
    SW_EXPECT_TRUE( listCell.empty() );
}

SW_TEST_CASE( TileMapViewModelCellTest, FloodFillStopsAtOtherValuesAndEdges )
{
    // 1 1 0
    // 0 1 0
    // 1 0 0   왼쪽 아래 1 은 대각선이라 이어지지 않는다
    const vector<uint64> listValue = { 1, 1, 0, 0, 1, 0, 1, 0, 0 };
    vector<int2>         listCell;
    TileMapViewModel::collectFloodFillCells( listValue, 3, 3, int2{ 0, 0 }, listCell );
    SW_EXPECT_EQUAL( size_t{ 3 }, listCell.size() );
    TileMapViewModel::collectFloodFillCells( listValue, 3, 3, int2{ 2, 2 }, listCell );
    SW_EXPECT_EQUAL( size_t{ 4 }, listCell.size() );
    TileMapViewModel::collectFloodFillCells( listValue, 3, 3, int2{ 3, 0 }, listCell );
    SW_EXPECT_TRUE( listCell.empty() );
    TileMapViewModel::collectFloodFillCells( listValue, 4, 3, int2{ 0, 0 }, listCell ); // 크기가 맞지 않는 값 목록
    SW_EXPECT_TRUE( listCell.empty() );
}

SW_TEST_CASE( TileMapViewModelCellTest, CellUnderThePointerFloorsTowardNegative )
{
    const int2 inside = TileMapViewModel::findCellAt( 25.0f, 9.0f, 10.0f );
    SW_EXPECT_EQUAL( 2, inside._x );
    SW_EXPECT_EQUAL( 0, inside._y );
    const int2 before = TileMapViewModel::findCellAt( -1.0f, -11.0f, 10.0f ); // 맵 왼쪽 위 밖은 음수다(0 번 칸이 아니다)
    SW_EXPECT_EQUAL( -1, before._x );
    SW_EXPECT_EQUAL( -2, before._y );
    SW_EXPECT_EQUAL( -1, TileMapViewModel::findCellAt( 5.0f, 5.0f, 0.0f )._x );
}

SW_TEST_CASE( TileGridUtilAtlasTest, CellAndUVRoundTrip )
{
    const float4 rect = TileGridUtil::computeCellUVRect( 5, 4, 2 );
    SW_EXPECT_NEAR( 0.25f, rect._x, 1e-5f );
    SW_EXPECT_NEAR( 0.5f, rect._y, 1e-5f );
    SW_EXPECT_NEAR( 0.25f, rect._z, 1e-5f );
    SW_EXPECT_NEAR( 0.5f, rect._w, 1e-5f );
    SW_EXPECT_TRUE( TileGridUtil::findCellAtUV( rect._x + 0.01f, rect._y + 0.01f, 4, 2 ) == 5 );
    SW_EXPECT_FALSE( TileGridUtil::findCellAtUV( 1.0f, 0.5f, 4, 2 ).has_value() );
    SW_EXPECT_FALSE( TileGridUtil::findCellAtUV( 0.5f, -0.1f, 4, 2 ).has_value() );
    SW_EXPECT_TRUE( TileGridUtil::findCellAtUV( 0.9f, 0.9f, 0, 0 ) == 0 ); // 틀린 격자는 한 칸으로 본다
}

// ---------------------------------------------------------------------- 문서: 값이 바뀌었을 때만 고쳤다고 한다

// 끌어 칠할 때 같은 칸에 머물면 프레임마다 "고쳤다" 가 나오면 안 된다. 저장 표시와 되돌리기 기록이 그 답을 따른다.
SW_TEST_CASE( TileMapViewModelTest, FlagBrushReportsOnlyRealChanges )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    SW_EXPECT_TRUE( Util::isWalkable( document, 1, 1 ) );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 1, 1 ) ) ); // 이미 켜져 있다

    document.setErase( true );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 1, 1 ) ) );
    SW_EXPECT_FALSE( Util::isWalkable( document, 1, 1 ) );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 1, 1 ) ) ); // 같은 칸에 머문다
    SW_EXPECT_EQUAL( 63u, document.countSelectedFlagCells() );
}

SW_TEST_CASE( TileMapViewModelTest, VisualBrushReportsOnlyRealChanges )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    Util::selectLayer( document, TileMapViewModel::PaintLayer::Visual );
    document.setErase( true );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) ); // 이미 새 칸의 값이다

    document.setErase( false );
    document.editPaintHeight() = 3;
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( document.getMap()._listVisual[0]._height ) );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );

    document.setErase( true ); // 지우기는 새 칸의 값으로 되돌린다
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( document.getMap()._listVisual[0]._height ) );
}

// 칸은 0..255 를 받는다 - 그대로 자르면 -1 이 255, 300 이 44 가 됐다.
SW_TEST_CASE( TileMapViewModelTest, VisualBrushClampsHeightAndAtlas )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    Util::selectLayer( document, TileMapViewModel::PaintLayer::Visual );
    document.editPaintHeight() = 300;
    document.editAtlasID()     = -1;
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    SW_EXPECT_EQUAL( 255, static_cast<int32>( document.getMap()._listVisual[0]._height ) );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( document.getMap()._listVisual[0]._atlasID ) );
}

// 스포이트로 집어 다시 칠해도 틴트가 줄어들지 않는다 - 내림이면 칠할 때마다 한 단계씩 어두워졌다.
SW_TEST_CASE( TileMapViewModelTest, PickedTintPaintsTheSameBytes )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    Util::selectLayer( document, TileMapViewModel::PaintLayer::Visual );
    for ( int32 byteValue = 0; byteValue <= 255; ++byteValue )
    {
        document.editTint()[0] = static_cast<float32>( byteValue ) / 255.0f;
        (void)document.applyToolInput( Util::makeBrushInput( 0, 0 ) );
        SW_REQUIRE_EQUAL( byteValue, static_cast<int32>( document.getMap()._listVisual[0]._tintR ) );
    }
}

SW_TEST_CASE( TileMapViewModelTest, WarpPaintReplacesAndErases )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    Util::selectLayer( document, TileMapViewModel::PaintLayer::Warp );
    document.setErase( true );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) ); // 지울 것이 없다

    document.setErase( false );
    document.editWarpTarget() = "maps/next.tilemap.xml";
    document.editWarpTileX()  = 4;
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, document.getMap()._listWarp.size() );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) ); // 같은 내용이다

    document.editWarpTileX() = 5;
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, document.getMap()._listWarp.size() ); // 칸마다 하나다
    SW_EXPECT_EQUAL( 5, document.getMap()._listWarp[0]._targetTileX );

    document.setErase( true );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) );
    SW_EXPECT_TRUE( document.getMap()._listWarp.empty() );
}

// 빈 대상은 같은 맵 워프다(스키마). 비었다고 칠하면서 지우지 않는다.
SW_TEST_CASE( TileMapViewModelTest, WarpWithoutTargetIsASameMapWarp )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    Util::selectLayer( document, TileMapViewModel::PaintLayer::Warp );
    document.editWarpTarget().clear();
    document.editWarpTileX() = 6;
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, document.getMap()._listWarp.size() );
    SW_EXPECT_TRUE( document.getMap()._listWarp[0]._targetMap.empty() );
    SW_EXPECT_EQUAL( 6, document.getMap()._listWarp[0]._targetTileX );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) );
}

/** @brief [TileMapViewModelTest] 타일맵이 아닌 대상으로는 칠하지 않는다 — 거절한 글을 빈 대상으로 칠하면 같은 맵 워프가 된다 */
SW_TEST_CASE( TileMapViewModelTest, WarpToSomethingOtherThanATileMapIsRefused )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    Util::selectLayer( document, TileMapViewModel::PaintLayer::Warp );
    SW_EXPECT_LOG( "AssetRef.WrongType" );
    document.editWarpTarget() = "maps/next.scene.xml";
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 2, 2 ) ) );
    SW_EXPECT_TRUE( document.getMap()._listWarp.empty() );
}

// 다시 칠해도 파일의 짝 id 가 남는다 - 지우고 새로 만들면 양쪽 짝이 끊겼다.
SW_TEST_CASE( TileMapViewModelTest, RepaintingAWarpKeepsItsPairID )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    TileMapData data;
    SW_REQUIRE_TRUE( data.resetTiles( 4, 4 ) );
    TileMapData::Warp warp{};
    warp._tileX     = 1;
    warp._targetMap = "maps/a.tilemap.xml";
    warp._pairID    = "door";
    data._listWarp.push_back( warp );
    SW_REQUIRE_TRUE( document.applyText( data.toXML() ) );

    Util::selectLayer( document, TileMapViewModel::PaintLayer::Warp );
    document.editWarpTarget() = "maps/b.tilemap.xml";
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 1, 0 ) ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, document.getMap()._listWarp.size() );
    SW_EXPECT_TRUE( document.getMap()._listWarp[0]._pairID == "door" );
    SW_EXPECT_TRUE( document.getMap()._listWarp[0]._targetMap == "maps/b.tilemap.xml" );
}

// 빠르게 끌어도 지난 칸에서 이번 칸까지 끊기지 않는다.
SW_TEST_CASE( TileMapViewModelTest, BrushStrokeFillsTheGapBetweenFrames )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setErase( true );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 4, 0 ) ) );
    for ( int32 x = 0; x <= 4; ++x )
    {
        SW_EXPECT_FALSE( Util::isWalkable( document, x, 0 ) );
    }
    // 눌렀다 뗀 뒤의 새 획은 지난 칸에서 잇지 않는다.
    TileMapToolInput release;
    release._hoverCell = int2{ 4, 0 };
    SW_EXPECT_FALSE( document.applyToolInput( release ) );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 7, 7 ) ) );
    SW_EXPECT_TRUE( Util::isWalkable( document, 5, 3 ) );
}

SW_TEST_CASE( TileMapViewModelTest, BrushOutsideTheMapEditsNothing )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setErase( true );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( -3, -3 ) ) );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( -3, 100 ) ) ); // 한 획으로 이어도 맵을 지나지 않는다
}

SW_TEST_CASE( TileMapViewModelTest, RectAppliesOnRelease )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setTool( TileMapViewModel::PaintTool::Rect );
    document.setErase( true );
    TileMapToolInput press;
    press._hoverCell   = int2{ 1, 1 };
    press._bClicked    = true;
    press._bButtonDown = true;
    SW_EXPECT_FALSE( document.applyToolInput( press ) );
    int2 start{};
    SW_EXPECT_TRUE( document.tryGetDragStart( start ) );
    SW_EXPECT_EQUAL( 1, start._x );

    TileMapToolInput release;
    release._hoverCell = int2{ 2, 2 };
    SW_EXPECT_TRUE( document.applyToolInput( release ) );
    SW_EXPECT_FALSE( document.tryGetDragStart( start ) );
    SW_EXPECT_EQUAL( 60u, document.countSelectedFlagCells() );

    SW_EXPECT_FALSE( document.applyToolInput( release ) ); // 놓은 뒤에는 다시 칠하지 않는다
}

SW_TEST_CASE( TileMapViewModelTest, LineAppliesOnReleaseAndSkipsOutsideCells )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setTool( TileMapViewModel::PaintTool::Line );
    document.setErase( true );
    TileMapToolInput press;
    press._hoverCell   = int2{ 0, 0 };
    press._bClicked    = true;
    press._bButtonDown = true;
    SW_EXPECT_FALSE( document.applyToolInput( press ) );

    TileMapToolInput release;
    release._hoverCell = int2{ 20, 0 }; // 맵 밖까지 그어도 맵 안 칸만 칠한다
    SW_EXPECT_TRUE( document.applyToolInput( release ) );
    SW_EXPECT_EQUAL( 56u, document.countSelectedFlagCells() );
    SW_EXPECT_FALSE( document.applyToolInput( release ) );
}

// 끌던 중 도구를 바꾸면 획을 버린다 - 남겨 두면 돌아왔을 때 옛 칸에서 이어 칠했다.
SW_TEST_CASE( TileMapViewModelTest, SwitchingToolDropsTheActiveDrag )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setTool( TileMapViewModel::PaintTool::Rect );
    TileMapToolInput press;
    press._hoverCell   = int2{ 1, 1 };
    press._bClicked    = true;
    press._bButtonDown = true;
    (void)document.applyToolInput( press );
    document.setTool( TileMapViewModel::PaintTool::Fill );
    int2 start{};
    SW_EXPECT_FALSE( document.tryGetDragStart( start ) );

    document.setErase( true );
    document.setTool( TileMapViewModel::PaintTool::Brush );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    document.setTool( TileMapViewModel::PaintTool::Picker );
    document.setTool( TileMapViewModel::PaintTool::Brush );
    (void)document.applyToolInput( Util::makeBrushInput( 4, 0 ) );
    SW_EXPECT_TRUE( Util::isWalkable( document, 2, 0 ) ); // (0,0) 에서 잇지 않았다
}

SW_TEST_CASE( TileMapViewModelTest, EveryPressStartsANewStroke )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    const uint32 first = document.getStrokeSerial();
    (void)document.applyToolInput( Util::makeBrushInput( 0, 0 ) ); // 끌기만 해서는 그대로다
    SW_EXPECT_EQUAL( first, document.getStrokeSerial() );
    TileMapToolInput press = Util::makeBrushInput( 1, 0 );
    press._bClicked        = true;
    (void)document.applyToolInput( press );
    SW_EXPECT_EQUAL( first + 1u, document.getStrokeSerial() );
}

SW_TEST_CASE( TileMapViewModelTest, FillChangesTheConnectedRegionOnly )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setErase( true );
    for ( int32 y = 0; y < 8; ++y ) // 가운데 벽
    {
        (void)document.applyToolInput( Util::makeBrushInput( 4, y ) );
    }
    TileMapToolInput release;
    (void)document.applyToolInput( release );
    SW_EXPECT_EQUAL( 56u, document.countSelectedFlagCells() );

    document.setTool( TileMapViewModel::PaintTool::Fill );
    TileMapToolInput click;
    click._hoverCell = int2{ 0, 0 };
    click._bClicked  = true;
    SW_EXPECT_TRUE( document.applyToolInput( click ) );
    SW_EXPECT_EQUAL( 24u, document.countSelectedFlagCells() ); // 오른쪽 3 칸 × 8

    // 이미 같은 값으로 채운 영역은 바뀐 것이 없다.
    click._hoverCell = int2{ 4, 0 };
    SW_EXPECT_FALSE( document.applyToolInput( click ) );

    click._hoverCell = int2{ 50, 50 };
    SW_EXPECT_FALSE( document.applyToolInput( click ) );
}

SW_TEST_CASE( TileMapViewModelTest, PickerReadsTheCellAndReturnsToTheBrush )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setTool( TileMapViewModel::PaintTool::Picker );
    TileMapToolInput click;
    click._hoverCell = int2{ 3, 3 };
    click._bClicked  = true;
    SW_EXPECT_FALSE( document.applyToolInput( click ) );
    SW_EXPECT_TRUE( document.getTool() == TileMapViewModel::PaintTool::Brush );
    SW_EXPECT_FALSE( document.isErase() ); // 켜진 칸을 집었다
}

// 집은 버튼을 누른 채 끌어도 놓을 때까지 칠하지 않는다.
SW_TEST_CASE( TileMapViewModelTest, PickerHoldDoesNotPaintUntilRelease )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setErase( true );
    SW_REQUIRE_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    TileMapToolInput release;
    (void)document.applyToolInput( release );

    document.setTool( TileMapViewModel::PaintTool::Picker );
    TileMapToolInput press = Util::makeBrushInput( 0, 0 );
    press._bClicked        = true;
    (void)document.applyToolInput( press ); // 꺼진 칸을 집었으니 지우기다
    SW_EXPECT_TRUE( document.isErase() );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 3, 3 ) ) );
    SW_EXPECT_TRUE( Util::isWalkable( document, 3, 3 ) );
    (void)document.applyToolInput( release );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 3, 3 ) ) );
}

SW_TEST_CASE( TileMapViewModelTest, DataLayerPaintsAndErasesToItsDefault )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    SW_REQUIRE_TRUE( document.addDataLayer( "Depth", 7 ) );
    SW_EXPECT_TRUE( document.getPaintLayer() == TileMapViewModel::PaintLayer::Data );
    SW_EXPECT_FALSE( document.addDataLayer( "Depth", 1 ) ); // 겹치는 이름
    SW_EXPECT_FALSE( document.addDataLayer( "", 1 ) );
    SW_EXPECT_FALSE( document.getStatus().empty() );

    document.editPaintDataValue() = 3;
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    SW_EXPECT_EQUAL( 1u, document.countDataCells() );
    SW_EXPECT_FALSE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    document.setErase( true );
    SW_EXPECT_TRUE( document.applyToolInput( Util::makeBrushInput( 0, 0 ) ) );
    SW_EXPECT_EQUAL( 0u, document.countDataCells() );
}

SW_TEST_CASE( TileMapViewModelTest, LayerListAndIndexAgree )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    SW_REQUIRE_TRUE( document.addDataLayer( "Depth", 0 ) );
    vector<const utf8*> listName;
    document.collectPaintLayerNames( listName );
    for ( int32 index = 0; index < static_cast<int32>( listName.size() ); ++index )
    {
        document.selectPaintLayer( index );
        SW_EXPECT_EQUAL( index, document.getPaintLayerIndex() );
    }
    SW_EXPECT_TRUE( string_view( listName.back() ) == "Depth" );
}

SW_TEST_CASE( TileMapViewModelTest, EdgeWarpCoversTheEdgeWithoutDuplicates )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    SW_EXPECT_FALSE( document.paintEdgeWarp( 0 ) ); // 대상이 없다
    SW_EXPECT_FALSE( document.paintEdgeWarp( -1 ) );
    SW_EXPECT_FALSE( document.paintEdgeWarp( 99 ) );
    document.editEdgePreset( 1 )._target = "maps/east.tilemap.xml";
    document.setErase( true );
    (void)document.applyToolInput( Util::makeBrushInput( 7, 3 ) ); // 동쪽 끝 한 칸을 막아 둔다
    SW_REQUIRE_TRUE( document.paintEdgeWarp( 1 ) );
    SW_EXPECT_EQUAL( size_t{ 8 }, document.getMap()._listWarp.size() );
    SW_EXPECT_TRUE( Util::isWalkable( document, 7, 3 ) ); // 넘어갈 칸은 걸을 수 있다
    SW_EXPECT_FALSE( document.paintEdgeWarp( 1 ) );       // 바뀐 칸이 없다
    SW_EXPECT_EQUAL( size_t{ 8 }, document.getMap()._listWarp.size() );
    document.editEdgePreset( 2 )._target = "maps/south.tilemap.xml";
    SW_REQUIRE_TRUE( document.paintEdgeWarp( 2 ) );
    SW_EXPECT_EQUAL( size_t{ 15 }, document.getMap()._listWarp.size() ); // 남동쪽 모서리는 겹친다
}

SW_TEST_CASE( TileMapViewModelTest, SnapshotRoundTripRestoresTheMap )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setErase( true );
    (void)document.applyToolInput( Util::makeBrushInput( 1, 1 ) );
    document.editName()   = "Cave";
    const string snapshot = document.captureText();

    TileMapToolInput release;
    (void)document.applyToolInput( release );
    (void)document.applyToolInput( Util::makeBrushInput( 2, 2 ) );
    document.editName() = "Other";
    SW_REQUIRE_TRUE( document.applyText( snapshot ) );
    SW_EXPECT_FALSE( Util::isWalkable( document, 1, 1 ) );
    SW_EXPECT_TRUE( Util::isWalkable( document, 2, 2 ) );
    SW_EXPECT_TRUE( string_view( document.editName().c_str() ) == "Cave" );
}

// 옛 번호로 다른 레이어를 칠하지 않는다.
SW_TEST_CASE( TileMapViewModelTest, SnapshotWithoutTheDataLayerGoesBackToFlags )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    const string before = document.captureText();
    SW_REQUIRE_TRUE( document.addDataLayer( "Depth", 0 ) );
    SW_REQUIRE_TRUE( document.applyText( before ) );
    SW_EXPECT_TRUE( document.getPaintLayer() == TileMapViewModel::PaintLayer::Flag );
}

SW_TEST_CASE( TileMapViewModelTest, OversizedResizeIsRefused )
{
    SW_EXPECT_LOG( "TileMapViewModel.TileMapResizeXBeyond" );
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.editInputWidth()  = 100000;
    document.editInputHeight() = 100000;
    SW_EXPECT_FALSE( document.applyInputSize() );
    SW_EXPECT_EQUAL( 8, document.getMap()._width );
    SW_EXPECT_FALSE( document.getStatus().empty() );

    document.editInputWidth()  = 0; // 0 은 1 로 올린다
    document.editInputHeight() = 3;
    SW_EXPECT_TRUE( document.applyInputSize() );
    SW_EXPECT_EQUAL( 1, document.getMap()._width );
    SW_EXPECT_EQUAL( 3, document.getMap()._height );
}

// 크기를 바꿔도 겹치는 칸 · 안에 남는 워프가 남는다(유니티 · Godot 와 같다) - 예전에는 모든 레이어를 지웠다.
SW_TEST_CASE( TileMapViewModelTest, ResizeKeepsOverlappingCellsAndWarps )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.setErase( true );
    (void)document.applyToolInput( Util::makeBrushInput( 1, 1 ) ); // 플래그
    TileMapToolInput release;
    (void)document.applyToolInput( release );
    document.setErase( false );
    SW_REQUIRE_TRUE( document.addDataLayer( "Cost", 2 ) );
    document.editPaintDataValue() = 9;
    (void)document.applyToolInput( Util::makeBrushInput( 2, 1 ) ); // 데이터
    (void)document.applyToolInput( release );
    document.editEdgePreset( 0 )._target = "maps/north.tilemap.xml";
    SW_REQUIRE_TRUE( document.paintEdgeWarp( 0 ) ); // y = 0 줄의 8 칸

    document.editInputWidth()  = 3;
    document.editInputHeight() = 12;
    SW_REQUIRE_TRUE( document.applyInputSize() );
    SW_EXPECT_FALSE( Util::isWalkable( document, 1, 1 ) );
    SW_EXPECT_TRUE( Util::isWalkable( document, 0, 11 ) ); // 새 칸은 기본값이다
    int32 value = 0;
    SW_REQUIRE_TRUE( document.getMap().tryGetCellData( 0, 2, 1, value ) );
    SW_EXPECT_EQUAL( 9, value );
    SW_REQUIRE_TRUE( document.getMap().tryGetCellData( 0, 2, 11, value ) );
    SW_EXPECT_EQUAL( 2, value );
    SW_EXPECT_EQUAL( size_t{ 3 }, document.getMap()._listWarp.size() ); // 맵 밖 워프는 빠진다

    SW_EXPECT_FALSE( document.applyInputSize() ); // 크기가 그대로다
}

// 스폰이 맵 밖이면 읽기가 거절한다 - 줄인 맵은 저장도 되돌리기도 실패했다.
SW_TEST_CASE( TileMapViewModelTest, ShrinkingKeepsTheMapReadable )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.editInputWidth()  = 1;
    document.editInputHeight() = 1;
    SW_REQUIRE_TRUE( document.applyInputSize() );
    SW_EXPECT_EQUAL( 0, document.getMap()._spawnX );
    SW_EXPECT_EQUAL( 0, document.getMap()._spawnY );
    TileMapData readBack;
    SW_EXPECT_TRUE( readBack.loadFromDetachedText( document.captureText() ) );
}

SW_TEST_CASE( TileMapViewModelTest, SpawnInputRefusesCellsOutsideTheMap )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.editInputSpawnX() = 8;
    SW_EXPECT_FALSE( document.applyInputSpawn() );
    SW_EXPECT_EQUAL( 1, document.editInputSpawnX() ); // 칸을 되돌린다
    SW_EXPECT_FALSE( document.getStatus().empty() );

    document.editInputSpawnX() = 7;
    document.editInputSpawnY() = 0;
    SW_EXPECT_TRUE( document.applyInputSpawn() );
    SW_EXPECT_EQUAL( 7, document.getMap()._spawnX );
    SW_EXPECT_FALSE( document.applyInputSpawn() ); // 그대로다

    TileMapData readBack;
    SW_REQUIRE_TRUE( readBack.loadFromDetachedText( document.captureText() ) );
    SW_EXPECT_EQUAL( 7, readBack._spawnX );
    SW_REQUIRE_TRUE( document.applyText( document.captureText() ) );
    SW_EXPECT_EQUAL( 7, document.editInputSpawnX() );
}

SW_TEST_CASE( TileMapViewModelTest, RemovingDataLayersFallsBackToFlags )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    SW_EXPECT_FALSE( document.removeSelectedDataLayer() ); // 플래그 레이어를 고른 상태다
    SW_REQUIRE_TRUE( document.addDataLayer( "A", 0 ) );
    SW_REQUIRE_TRUE( document.addDataLayer( "B", 0 ) );
    SW_EXPECT_TRUE( document.removeSelectedDataLayer() );
    SW_EXPECT_TRUE( document.getPaintLayer() == TileMapViewModel::PaintLayer::Data );
    SW_EXPECT_EQUAL( 0, document.getDataLayerIndex() );
    SW_EXPECT_TRUE( document.removeSelectedDataLayer() );
    SW_EXPECT_TRUE( document.getPaintLayer() == TileMapViewModel::PaintLayer::Flag );
    SW_EXPECT_TRUE( document.getMap()._listDataLayer.empty() );
}

// 없는 파일은 새 문서다 - 앞 문서의 내용으로 시작하면 저장할 때 그 내용이 새 파일에 쓰였고, "저장 안 함" 도 편집을 버리지 못했다.
SW_TEST_CASE( TileMapViewModelTest, MissingFileStartsANewMap )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    document.editInputWidth() = 12;
    SW_REQUIRE_TRUE( document.applyInputSize() );
    SW_REQUIRE_TRUE( document.addDataLayer( "Depth", 0 ) );

    const AbsolutePath missingPath = test::makeScratchPath( "SwTileMapDocumentMissing.tilemap.xml" );
    SW_EXPECT_TRUE( document.loadDocument( missingPath.str() ) == ToolAssetLoadResult::Missing );
    SW_EXPECT_EQUAL( TileMapViewModel::kNewMapSide, document.getMap()._width );
    SW_EXPECT_TRUE( document.getMap()._listDataLayer.empty() );
    SW_EXPECT_TRUE( document.getPaintLayer() == TileMapViewModel::PaintLayer::Flag );
}

/** @brief [TileMapViewModelTest] 300 자가 넘는 문서 경로도 저장 자리에 그대로 남는다. 결함이면 256 칸 버퍼가 경로를 잘라 다른 자리에 저장한다 */
SW_TEST_CASE( TileMapViewModelTest, LongDocumentPathIsKeptWhole )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );

    string relative;
    for ( int32 depth = 0; depth < 4; ++depth )
    {
        relative += string( 80, 'd' );
        relative += '/';
    }
    relative += "SwTileMapLongPath.tilemap.xml";
    const AbsolutePath longPath = test::makeScratchPath( relative );
    SW_REQUIRE_TRUE( longPath.str().size() > 300 );
    SW_EXPECT_TRUE( document.loadDocument( longPath.str() ) == ToolAssetLoadResult::Missing );
    SW_EXPECT_TRUE( string_view( document.getPath() ) == string_view( longPath.str() ) );
}

SW_TEST_CASE( TileMapViewModelTest, SaveAndLoadRoundTripWithStatus )
{
    const AbsolutePath path = test::makeScratchPath( "SwTileMapDocumentRoundTrip.tilemap.xml" );
    {
        const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
        TileMapViewModel           document;
        document.setDocumentEditRecorder( documentRecorder );
        document.getMutablePath()  = path.c_str();
        document.setErase( true );
        (void)document.applyToolInput( Util::makeBrushInput( 1, 1 ) );
        AssetWriter writer{ AssetWriteBaseline::Captured };
        SW_REQUIRE_TRUE( document.saveDocument( writer ) );
        SW_EXPECT_FALSE( document.getStatus().empty() );
    }
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    SW_EXPECT_TRUE( document.loadDocument( path.str() ) == ToolAssetLoadResult::Loaded );
    SW_EXPECT_FALSE( Util::isWalkable( document, 1, 1 ) );
    (void)FileUtil::removeFile( path );
}

SW_TEST_CASE( TileMapViewModelTest, DescribeCellReadsTheSelectedLayer )
{
    const DocumentEditRecorder documentRecorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, []( string_view ) {} ) }; // 편집 연산은 알린다 — 문서 패널 대신 받는다
    TileMapViewModel           document;
    document.setDocumentEditRecorder( documentRecorder );
    SW_EXPECT_TRUE( document.describeCell( 99, 0 ).empty() );
    SW_EXPECT_TRUE( document.describeCell( 1, 2 ) == "1, 2: 1" ); // 걷기 플래그
    SW_REQUIRE_TRUE( document.addDataLayer( "Depth", 7 ) );
    SW_EXPECT_TRUE( document.describeCell( 1, 2 ) == "1, 2: 7" );
    Util::selectLayer( document, TileMapViewModel::PaintLayer::Warp );
    SW_EXPECT_TRUE( document.describeCell( 1, 2 ) == "1, 2" );
}

// ---------------------------------------------------------------------- 캔버스 보기

SW_TEST_CASE( TileMapCanvasViewTest, WheelKeepsTheCellUnderThePointer )
{
    TileMapCanvasView view;
    const float2      pointer{ 100.0f, 60.0f };
    const float32     oldCell = view.computeCellSize( 1.0f );
    const float32     cellX   = ( pointer._x - view.getPan()._x ) / oldCell;
    view.applyWheel( 3.0f, pointer );
    SW_EXPECT_NEAR( 1.3f, view.getZoom(), 1e-5f );
    SW_EXPECT_NEAR( cellX, ( pointer._x - view.getPan()._x ) / view.computeCellSize( 1.0f ), 1e-3f );

    view.applyWheel( -1000.0f, pointer ); // 범위 안에서 멈춘다
    SW_EXPECT_NEAR( TileMapCanvasView::kMinZoom, view.getZoom(), 1e-5f );
    view.reset();
    SW_EXPECT_NEAR( 1.0f, view.getZoom(), 1e-5f );
    SW_EXPECT_NEAR( TileMapCanvasView::kMargin, view.getPan()._x, 1e-5f );
}

// 큰 맵은 보이는 칸만 그린다.
SW_TEST_CASE( TileMapViewModelCellTest, VisibleCellsAreClippedToCanvasAndMap )
{
    TileCellRange range = TileMapViewModel::computeVisibleCells( float2{ -25.0f, 5.0f }, float2{ 100.0f, 30.0f }, 10.0f, 2048, 2048 );
    SW_EXPECT_EQUAL( 2, range._min._x );
    SW_EXPECT_EQUAL( 13, range._max._x );
    SW_EXPECT_EQUAL( 0, range._min._y );
    SW_EXPECT_EQUAL( 3, range._max._y );

    range = TileMapViewModel::computeVisibleCells( float2{ 0.0f, 0.0f }, float2{ 1000.0f, 1000.0f }, 10.0f, 4, 4 );
    SW_EXPECT_EQUAL( 4, range._max._x );

    range = TileMapViewModel::computeVisibleCells( float2{ -5000.0f, 0.0f }, float2{ 100.0f, 100.0f }, 10.0f, 4, 4 ); // 맵이 화면 밖이다
    SW_EXPECT_EQUAL( range._min._x, range._max._x );

    range = TileMapViewModel::computeVisibleCells( float2{ 0.0f, 0.0f }, float2{ 100.0f, 100.0f }, 0.0f, 4, 4 );
    SW_EXPECT_EQUAL( 0, range._max._x );
}

/** @brief [TileMapViewModelTest] 편집 연산 한 번은 알림 한 번이고 되돌리기 이름은 모델이 정한다(감사 E-16). 바뀐 것이 없으면 알리지 않는다 */
SW_TEST_CASE( TileMapViewModelTest, EditOperationNotifiesOnceWithModelName )
{
    uint32                     count{ 0 };
    string                     lastLabel;
    const DocumentEditRecorder recorder{ SW_DELEGATE_LAMBDA( DocumentEditRecorder::RecordDelegate, [&count, &lastLabel]( string_view label )
    {
        ++count;
        lastLabel = string{ label };
    } ) };
    TileMapViewModel           document;
    document.setDocumentEditRecorder( recorder );
    document.commitName();
    SW_EXPECT_EQUAL( count, 1u );
    SW_EXPECT_TRUE( lastLabel == "Edit Tile Map Name" );
    SW_EXPECT_FALSE( document.removeSelectedDataLayer() ); // 고른 데이터 레이어가 없다 — 바뀐 것이 없다
    SW_EXPECT_EQUAL( count, 1u );
}

SW_TEST_FILE_END()
