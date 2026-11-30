/**
 * @file TextDirection.h
 * @brief 글의 쓰기 방향입니다. 셰이핑 런 · 문단 방향(Text), 문화권(Localization), 위젯 흐름 방향(UI)이 같은 열거를 쓴다.
 * @details 언리얼 `ETextFlowDirection` · `EFlowDirection` 자리다. 위젯의 "부모를 따름" 은 열거에 넣지 않고 `optional<TextDirection>` 으로 둔다
 *          (셰이퍼 · 양방향 알고리즘에 풀리지 않은 값이 닿지 않는다). 리플렉션 열거라 Text · Localization 보다 아래 층인 여기에 둔다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 글의 쓰기 방향입니다. */
    ENUM()
    enum class TextDirection : uint8
    {
        LeftToRight,
        RightToLeft
    };
} // namespace sw
