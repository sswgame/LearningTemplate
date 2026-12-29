#include "pch.h"

#include "Core/CommandLine/CommandLine.h"

#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/WindowMonitor.h"
#include "Engine/System/Subsystem/EngineDevArguments.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Window/GenericWindowTestAccess.h"

SW_TEST_FILE_BEGIN( TestWindowTile )

// WindowTileTest — 창 바둑판 칸의 자리(`GenericWindow::computeTilePosition`): 원점은 작업 영역, 칸 간격은 클라이언트 크기 + 창 틀 양쪽 두께, 모자라면 작업 영역 안으로(nogpu).
// WindowClipboardLimitTest — 플랫폼 창이 같이 쓰는 클립보드 받기 한도(`GenericWindow::appendClipboardChunk`).

using namespace sw;

namespace
{
    /** @brief 넉넉한 작업 영역(4K, 원점 0) — 간격 그대로 쌓인다. */
    const WindowMonitorRect kWideWorkArea{
        int2{   0,    0},
        int2{3840, 2160}
    };
} // namespace

/**
 * @brief [WindowTileTest] 열은 가로로 클라이언트 너비 + 왼 · 오른 틀만큼, 행은 세로로 클라이언트 높이 + 위 · 아래 틀만큼 띄운다
 */
SW_TEST_CASE( WindowTileTest, StrideIsClientPlusBothFrameSides )
{
    WindowFrameExtents extents;
    extents._left   = 7;
    extents._top    = 31;
    extents._right  = 9;
    extents._bottom = 8;
    int32 x         = -1;
    int32 y         = -1;

    GenericWindowTestAccess::computeTilePosition( WindowTileSlot{ 0, 2 }, 640, 360, extents, kWideWorkArea, x, y );
    SW_EXPECT_EQUAL( 0, x );
    SW_EXPECT_EQUAL( 0, y );

    GenericWindowTestAccess::computeTilePosition( WindowTileSlot{ 1, 2 }, 640, 360, extents, kWideWorkArea, x, y );
    SW_EXPECT_EQUAL( 640 + 7 + 9, x );
    SW_EXPECT_EQUAL( 0, y );

    GenericWindowTestAccess::computeTilePosition( WindowTileSlot{ 3, 2 }, 640, 360, extents, kWideWorkArea, x, y );
    SW_EXPECT_EQUAL( 640 + 7 + 9, x );
    SW_EXPECT_EQUAL( 360 + 31 + 8, y );
}

/**
 * @brief [WindowTileTest] 틀이 없으면(Wayland 처럼 장식 없는 창) 칸이 클라이언트 크기로 맞붙고, 한 열이면 아래로만 쌓인다
 */
SW_TEST_CASE( WindowTileTest, NoFrameAndSingleColumn )
{
    int32 x = -1;
    int32 y = -1;
    GenericWindowTestAccess::computeTilePosition( WindowTileSlot{ 2, 1 }, 800, 600, WindowFrameExtents{}, kWideWorkArea, x, y );
    SW_EXPECT_EQUAL( 0, x );
    SW_EXPECT_EQUAL( 1200, y );
}

/**
 * @brief [WindowTileTest] 작은 모니터(1920×1080, 작업 표시줄 40 · 왼쪽 패널 60)에서 2×2 칸(1280×720 창)은 작업 영역 안이다 — 원점은 작업 영역 왼쪽 위,
 *        가로 간격은 두 열이 너비에 들어가게 좁히고(겹침을 나눈다), 둘째 행은 작업 영역 아래끝에 붙는다
 */
SW_TEST_CASE( WindowTileTest, SmallMonitorKeepsEveryTileInsideTheWorkArea )
{
    const WindowMonitorRect workArea{
        int2{  60,    0},
        int2{1860, 1040}
    };
    int32 x = -1;
    int32 y = -1;

    GenericWindowTestAccess::computeTilePosition( WindowTileSlot{ 0, 2 }, 1280, 720, WindowFrameExtents{}, workArea, x, y );
    SW_EXPECT_EQUAL( 60, x );
    SW_EXPECT_EQUAL( 0, y );

    GenericWindowTestAccess::computeTilePosition( WindowTileSlot{ 3, 2 }, 1280, 720, WindowFrameExtents{}, workArea, x, y );
    SW_EXPECT_EQUAL( 60 + ( 1860 - 1280 ), x ); // 오른쪽 끝이 작업 영역 오른쪽 끝
    SW_EXPECT_EQUAL( 1040 - 720, y );           // 아래끝이 작업 표시줄 위
}

/**
 * @brief [WindowTileTest] 열 수 · 칸 번호는 상한 안만 받고(`createMainWindow` 가 거절한다), 상한 안의 큰 열 수 × 넓은 틀도 넘침 없이 작업 영역 안에 놓는다
 */
SW_TEST_CASE( WindowTileTest, LargeColumnCountIsBoundedAndDoesNotOverflow )
{
    const int32 maxIndex       = EngineDevArguments::kWindowTile._maxValue;
    const int32 maxColumnCount = EngineDevArguments::kWindowTileColumns._maxValue;
    SW_EXPECT_TRUE( ( WindowTileSlot{ maxIndex, maxColumnCount }.isValid() ) );
    SW_EXPECT_FALSE( ( WindowTileSlot{ 0, maxColumnCount + 1 }.isValid() ) );
    SW_EXPECT_FALSE( ( WindowTileSlot{ maxIndex + 1, 1 }.isValid() ) );
    SW_EXPECT_FALSE( ( WindowTileSlot{ 0, 0 }.isValid() ) );
    SW_EXPECT_FALSE( ( WindowTileSlot{ -1, 2 }.isValid() ) );

    // 64 열 × 4 천만 픽셀 틀은 int32 곱이면 넘친다. 간격이 0 으로 줄어 모든 열이 작업 영역 왼쪽에 놓인다.
    int32 x = -1;
    int32 y = -1;
    GenericWindowTestAccess::computeTilePosition( WindowTileSlot{ 63, maxColumnCount }, 40000000, 600, WindowFrameExtents{}, kWideWorkArea, x, y );
    SW_EXPECT_EQUAL( 0, x );
    SW_EXPECT_EQUAL( 0, y );
}

/**
 * @brief [WindowClipboardLimitTest] 클립보드 조각 잇기는 합이 `kClipboardMaxBytes` 를 넘으면 잇지 않는다(X11 INCR · Wayland 파이프가 같이 쓰는 한도)
 */
SW_TEST_CASE( WindowClipboardLimitTest, ChunkStopsAtTheSharedLimit )
{
    string text( GenericWindow::kClipboardMaxBytes - 2, 'a' );
    SW_EXPECT_TRUE( GenericWindow::appendClipboardChunk( text, "bb" ) );
    SW_EXPECT_EQUAL( GenericWindow::kClipboardMaxBytes, text.size() );
    SW_EXPECT_FALSE( GenericWindow::appendClipboardChunk( text, "c" ) );
    SW_EXPECT_EQUAL( GenericWindow::kClipboardMaxBytes, text.size() );
}

SW_TEST_FILE_END()
