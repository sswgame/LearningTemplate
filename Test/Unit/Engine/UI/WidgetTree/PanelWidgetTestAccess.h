/**
 * @file PanelWidgetTestAccess.h
 * @brief 테스트가 `PanelWidget` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/UI/WidgetTree/PanelWidget.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "PanelWidgetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PanelWidgetTestAccess @brief `PanelWidget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PanelWidgetTestAccess
    {
        static constexpr const utf8* kSetClipChildren = "setClipChildren";

        static void setClipChildren( PanelWidget& self, bool bClip ) { test::ReflectedMethod<void( bool )>::call( self, kSetClipChildren, bClip ); }
    };
} // namespace sw
