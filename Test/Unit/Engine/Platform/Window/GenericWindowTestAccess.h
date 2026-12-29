/**
 * @file GenericWindowTestAccess.h
 * @brief 테스트가 `GenericWindow` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/WindowMonitor.h"

#if defined( SW_SHIPPING )
    #error "GenericWindowTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GenericWindowTestAccess @brief `GenericWindow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GenericWindowTestAccess
    {
        static bool hasPendingResize( const GenericWindow& self ) { return self._bResizePending == SW_TRUE; }
        static void computeTilePosition( const WindowTileSlot& slot, uint32 clientWidth, uint32 clientHeight, const WindowFrameExtents& extents, const WindowMonitorRect& workArea, int32& outX, int32& outY ) { GenericWindow::computeTilePosition( slot, clientWidth, clientHeight, extents, workArea, outX, outY ); }
    };
} // namespace sw
