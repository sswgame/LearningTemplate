/**
 * @file GenericWindowTestAccess.h
 * @brief 테스트가 `GenericWindow` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/WindowMonitor.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GenericWindowTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GenericWindowTestAccess @brief `GenericWindow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GenericWindowTestAccess
    {
        static constexpr const utf8* kResizePendingField = "_bResizePending";
        static constexpr const utf8* kComputeTilePosition = "computeTilePosition";

        static bool hasPendingResize( const GenericWindow& self ) { return test::ReflectedFieldRead::read<bool>( self, kResizePendingField ); }
        static void computeTilePosition( const WindowTileSlot& slot, uint32 clientWidth, uint32 clientHeight, const WindowFrameExtents& extents, const WindowMonitorRect& workArea, int32& outX, int32& outY ) { test::ReflectedMethod<void( const WindowTileSlot&, uint32, uint32, const WindowFrameExtents&, const WindowMonitorRect&, int32&, int32& )>::callStatic<GenericWindow>( kComputeTilePosition, slot, clientWidth, clientHeight, extents, workArea, outX, outY ); }
    };
} // namespace sw
