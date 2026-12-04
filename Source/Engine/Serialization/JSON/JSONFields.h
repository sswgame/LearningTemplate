/**
 * @file JSONFields.h
 * @brief JSON 객체 하나의 키를 리플렉션 구조체 하나로 읽는 창구입니다(`XMLFields` 의 JSON 짝).
 * @details 받는 키 · 필수 · 범위는 그 구조체의 `PROPERTY` 가 정본이다. 읽는 코드가 키를 손으로 늘어놓지 않는다.
 *          읽기 규칙은 `XMLFields` 와 같다. `readProperties` 는 적지 않은 칸을 형식의 기본값으로 되돌리고, 값을 물려받은 구조체(프리셋 상속 · 덮어쓰기) 위에 겹쳐 읽는 곳은 `overlayProperties` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Serialization/XML/XMLFields.h"

#include <initializer_list>

namespace sw
{
    class JSONValue;

    struct TypeInfo;

    /**
     * @struct JSONFields
     * @brief 리플렉션 스키마로 JSON 객체를 읽는 함수 묶음입니다.
     */
    struct SW_API JSONFields
    {
        /**
         * @brief 객체 @p object 의 키를 리플렉션 구조체(@p pInstance, @p typeInfo)에 엄격하게 읽습니다.
         * @details 키 이름은 `XMLFields::getAttributeName` 규칙이다(`_bGenerateMips` → `generateMips`, `PROPERTY( Name = "clips" )` → `clips`).
         *          적지 않은 칸은 형식의 기본값(@p pDefaults, 타입 지정 버전은 `TDef{}`)으로 되돌린다(`XMLFields::readProperties` 와 같은 규칙). 손 읽기 키는 되돌리지 않는다.
         *          `PROPERTY( Required )` 칸이 빠지면 오류이고, 모르는 키 · 읽지 못한 값 · `Min`/`Max` 밖 값도 이름과 함께 오류다.
         *          리플렉션 구조체 칸은 객체를 받아 같은 규칙으로 들어간다. 벡터 · 색 칸(`float3` · `float4`)은 글 `"1,2,3"` 과 숫자 배열 `[1, 2, 3]` 을 둘 다 받는다.
         *          @p listHandRead 의 키는 부르는 쪽이 따로 읽는다.
         * @return 오류가 하나도 없으면 true 입니다. 오류가 있어도 읽을 수 있는 칸은 채웁니다.
         */
        [[nodiscard]] static bool readProperties( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                                  std::initializer_list<string_view> listHandRead = {} );
        /** @brief `readProperties` 의 타입 지정 버전입니다. 새 `TDef{}` 에 읽어 돌려준다(`XMLFields::readProperties<TDef>` 와 같은 꼴, `PropertyReadResult`). */
        template <typename TDef>
        [[nodiscard]] static PropertyReadResult<TDef> readProperties( const JSONValue& object, string_view sourceName, std::initializer_list<string_view> listHandRead = {} )
        {
            PropertyReadResult<TDef> result{};
            result._bValid = readKeys( object, &result._value, nullptr, *TDef::StaticType(), sourceName, listHandRead );
            return result;
        }
        /**
         * @brief `readProperties` 와 같되 적지 않은 칸은 @p pInstance 의 지금 값을 그대로 둡니다.
         * @details 지금 값이 계약인 곳만 쓴다: 부모 프리셋을 물려받은 규칙, 고른 규칙 위에 얹는 에셋별 덮어쓰기. 새 값을 읽는 곳은 `readProperties` 다.
         */
        [[nodiscard]] static bool overlayProperties( const JSONValue& object, void* pInstance, const TypeInfo& typeInfo, string_view sourceName,
                                                     std::initializer_list<string_view> listHandRead = {} );
        /** @brief `overlayProperties` 의 타입 지정 버전입니다. */
        template <typename TDef>
        [[nodiscard]] static bool overlayProperties( const JSONValue& object, TDef& inoutDef, string_view sourceName, std::initializer_list<string_view> listHandRead = {} )
        {
            return overlayProperties( object, &inoutDef, *TDef::StaticType(), sourceName, listHandRead );
        }
        /**
         * @brief 객체의 키가 모두 @p listKnownKey 안에 있는지 봅니다. 객체가 아니거나 모르는 키가 있으면 이름을 오류로 남기고 false 입니다.
         * @details 구조체 없이 손으로 읽는 객체(파일 루트, 표 모양 데이터)가 쓴다. 철자가 틀린 키가 읽히지 않은 채 지나가지 않게 한다.
         */
        [[nodiscard]] static bool hasOnlyKnownKeys( const JSONValue& object, std::initializer_list<string_view> listKnownKey, string_view sourceName );

    private:
        /** @brief `readProperties` · `overlayProperties` 의 몸통입니다. @p pDefaults 가 nullptr 이면 덮어쓰기입니다. */
        [[nodiscard]] static bool readKeys( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName,
                                            std::initializer_list<string_view> listHandRead );
    };
} // namespace sw
