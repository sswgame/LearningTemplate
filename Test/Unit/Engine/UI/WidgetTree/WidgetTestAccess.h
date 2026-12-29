/**
 * @file WidgetTestAccess.h
 * @brief 테스트가 `Widget` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/UI/WidgetTree/Widget.h"

#if defined( SW_SHIPPING )
    #error "WidgetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct WidgetTestAccess @brief `Widget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WidgetTestAccess
    {
        static WidgetDirty getDirtyFlags( const Widget& self ) { return self._dirtyFlags; }
        static bool        hasFocus( const Widget& self ) { return self.hasFocus(); }
        static bool        hasPointerCapture( const Widget& self ) { return self.hasPointerCapture(); }
    };
} // namespace sw
