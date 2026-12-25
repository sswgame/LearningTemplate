/**
 * @file NamedText.h
 * @brief 이름 · 글 한 쌍의 반사 구조체입니다. 이름을 데이터가 정하는 속성 · 키를 받는 목록 칸의 원소다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct NamedText
     * @brief 이름 · 글 한 쌍입니다. 열린 이름 목록은 `PROPERTY( ExtraAttributes ) vector<NamedText>` 로 받고, 종류를 고른 뒤 `XMLFields::readNamedValues` 로 그 구조체에 읽는다.
     * @details 값이 글이 아니면(수 · JSON 원문 `PROPERTY( RawJSON )`) 값 칸의 형식 · 지정자가 다르므로 제 원소 구조체를 둔다.
     */
    REFLECT()
    struct SW_API NamedText
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        string _value{};
    };
} // namespace sw
