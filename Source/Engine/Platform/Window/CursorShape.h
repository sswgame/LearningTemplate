/**
 * @file CursorShape.h
 * @brief OS 마우스 커서의 모양입니다(`InputSubsystem::setCursorShape`). 런타임 UI 위젯의 커서 칸(`Widget::getCursorShape`)도 같은 열거를 쓴다.
 * @details 언리얼 `EMouseCursor` 하나를 창 · Slate 위젯이 함께 쓰는 자리다. 위젯의 "부모를 따름" 은 열거에 넣지 않고 `optional<CursorShape>` 로 둔다(창에 풀리지 않은 값이 닿지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief OS 커서 모양입니다. 플랫폼마다 표준 커서로 옮긴다(Win32 `IDC_*`, X11 `XC_*`). 리플렉션 열거(UI 문서의 위젯 `_cursorShape` 칸)입니다.
     *  열거자의 글(`EnumNameCache::getEnumText`)이 브라우저 CSS `cursor` 이름이다(웹 창이 캔버스에 건다 — https://developer.mozilla.org/docs/Web/CSS/cursor). */
    ENUM()
    enum class CursorShape : uint8
    {
        Arrow            ENUMERATOR( Text = "default" ) = 0, ///< 기본 화살표
        Hand             ENUMERATOR( Text = "pointer" ),     ///< 누를 수 있는 것(단추 · 링크)
        TextBeam         ENUMERATOR( Text = "text" ),        ///< 글을 고르거나 쓰는 곳(I 빔)
        ResizeHorizontal ENUMERATOR( Text = "ew-resize" ),   ///< 좌우로 크기 바꾸기
        ResizeVertical   ENUMERATOR( Text = "ns-resize" ),   ///< 위아래로 크기 바꾸기
        NotAllowed       ENUMERATOR( Text = "not-allowed" ), ///< 할 수 없음
        Count,                                               ///< 모양 수. 플랫폼마다의 커서 표 크기를 맞춘다
    };

    /** @brief 숨긴 커서의 CSS 이름입니다. */
    inline constexpr const utf8* kHiddenCursorCSSName = "none";
} // namespace sw
