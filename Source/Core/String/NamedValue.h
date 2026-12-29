/**
 * @file NamedValue.h
 * @brief 이름 → 값 쌍의 표(`NamedValue`)와 그 찾기(`NamedValue::tryGet`)입니다. 순서와 상관없는 표가 쓴다 — 열거자마다 한 줄인 표는 `EnumArray::makeKeyed`(EnumArray.h), 리플렉션 열거형의 이름은 `EnumNameCache::tryParseEnum` 이다.
 * @details 이름은 철자 그대로 견준다. 대소문자를 무시하면 이름마다 별칭이 생기고(같은 값을 여러 철자로 적는 데이터가 쌓인다) 리플렉션 `EnumInfo` 의 텍스트 읽기와도 규칙이 갈린다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @struct NamedValue
     * @brief 이름 → 값 표의 한 줄입니다(순서와 상관없는 표). 표는 `static constexpr NamedValue<E> kArrName[] = { { "Name", E::Value }, … }` 로 적는다.
     */
    template <typename T>
    struct NamedValue
    {
        const utf8* _pName;
        T           _value;

        /** @brief 표 @p arrEntry 에서 @p name 과 철자가 같은 줄의 값을 @p outValue 에 씁니다. 없으면 false 이고 @p outValue 는 그대로입니다. */
        template <size_t Count>
        [[nodiscard]] static bool tryGet( const NamedValue ( &arrEntry )[Count], string_view name, T& outValue )
        {
            for ( const NamedValue& entry : arrEntry )
            {
                if ( name == string_view( entry._pName ) )
                {
                    outValue = entry._value;
                    return true;
                }
            }
            return false;
        }
    };
} // namespace sw
