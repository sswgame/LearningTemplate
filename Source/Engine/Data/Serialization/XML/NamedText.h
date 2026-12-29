/**
 * @file NamedText.h
 * @brief 이름 · 글 한 쌍의 반사 구조체와, 이름을 데이터가 정하는 속성 · 키를 받는 목록 형식입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct NamedText
     * @brief 이름 · 글 한 쌍입니다. 열린 이름 목록은 `ExtraAttributeList<NamedText>` 로 받고, 종류를 고른 뒤 `XMLFields::readNamedValues` 로 그 구조체에 읽는다.
     * @details 값이 글이 아니면(수 · JSON 원문 `RawJSONText`) 값 칸의 형식이 다르므로 제 원소 구조체를 둔다.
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

    /**
     * @struct ExtraAttributeList
     * @brief 선언하지 않은 이름의 속성(JSON 은 키)을 모두 받는 목록입니다. 원소 구조체 @p TEntry 의 첫 칸이 이름, 둘째 칸이 값입니다.
     * @details 이름의 종류를 데이터가 정하는 원소(능력치 · 노드 매개변수)에만 쓴다(System.Text.Json `JsonExtensionData` 자리). 읽기 · 쓰기가 다르게 다루는 까닭이 칸 형식에 있어
     *          따로 적는 지정자가 없다 — 파서가 이 형식을 보고 `PropertyMetadataFlag::ExtraAttributes` 를 켠다.
     */
    template <typename TEntry>
    struct ExtraAttributeList : public vector<TEntry>
    {
        using vector<TEntry>::vector;
    };
} // namespace sw
