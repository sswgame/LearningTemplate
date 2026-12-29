/**
 * @file UIPointerStateTestAccess.h
 * @brief 테스트가 `UIPointerState` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/UI/WidgetTree/UIPointerState.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "UIPointerStateTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct UIPointerStateTestAccess @brief `UIPointerState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIPointerStateTestAccess
    {
        static constexpr const utf8* kCapturedField = "_captured";

        static WidgetID getCapturedWidget( const UIPointerState& self ) { return test::ReflectedFieldRead::readReference<WidgetID>( self, kCapturedField ); }
    };
} // namespace sw
