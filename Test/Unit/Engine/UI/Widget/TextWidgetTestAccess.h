/**
 * @file TextWidgetTestAccess.h
 * @brief 테스트가 `TextWidget` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/UI/Widget/TextWidget.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "TextWidgetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TextWidgetTestAccess @brief `TextWidget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextWidgetTestAccess
    {
        static constexpr const utf8* kLocalizedField = "_bLocalized";

        static bool isLocalized( const TextWidget& self ) { return test::ReflectedFieldRead::read<bool>( self, kLocalizedField ); }
    };
} // namespace sw
