/**
 * @file UIScreenTestAccess.h
 * @brief 테스트가 `UIScreen` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "UIScreenTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct UIScreenTestAccess @brief `UIScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIScreenTestAccess
    {
        static constexpr const utf8* kAddBinding = "addBinding";
        static constexpr const utf8* kGetCommandSource = "getCommandSource";

        static void    addBinding( UIScreen& self, const UIBindingDef& binding ) { test::ReflectedMethod<void( const UIBindingDef& )>::call( self, kAddBinding, binding ); }
        static Widget* getCommandSource( const UIScreen& self ) { return test::ReflectedMethod<Widget*()>::call( self, kGetCommandSource ); }
    };
} // namespace sw
