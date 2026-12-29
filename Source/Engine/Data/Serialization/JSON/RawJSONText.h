/**
 * @file RawJSONText.h
 * @brief JSON 값의 원문을 드는 칸 형식입니다. 이 빌드가 모르는 값을 형식까지 보존하거나, 다른 형식이 다시 읽을 객체에 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /**
     * @struct RawJSONText
     * @brief JSON 값 하나의 원문(한 줄)입니다. `"글"` 의 따옴표 · `true` · `[1,2]` 가 그대로 남아 다시 쓰면 같은 값입니다(Jackson `@JsonRawValue` 자리).
     * @details 빈 글은 적지 않은 것이다. `ExtraAttributeList` 원소의 값 칸이면 목록이 받는 값도 원문이다. XML · 바이너리는 글로 싣는다(`SerializeContext::registerTextValue`).
     *          글을 다루는 뜻이 형식에 있어 `string` 칸에 따로 적는 지정자가 없고, 글이 아닌 칸에 잘못 다는 일도 없다.
     */
    struct RawJSONText
    {
        static constexpr const utf8* kTypeName = "RawJSONText"; ///< 리플렉션 형식 이름(글 처리기가 이 이름으로 등록된다)

        string _text{};

        /** @brief @p typeName 이 이 형식이면 true 입니다. JSON 읽기 · 쓰기가 글 처리기보다 먼저 묻는다. */
        [[nodiscard]] static bool isRawType( const hashed_string& typeName )
        {
            static const hashed_string s_typeName{ kTypeName };
            return typeName == s_typeName;
        }

        /** @brief 저장 글(원문 그대로)입니다. */
        [[nodiscard]] string toText() const { return _text; }
        /** @brief @p other 와 저장 글이 같은지입니다. */
        [[nodiscard]] bool hasSameText( const RawJSONText& other ) const { return _text == other._text; }
        /** @brief 저장 글을 그대로 넣습니다. JSON 인지는 쓸 때 본다(`JSONValue::assignRawText`). */
        [[nodiscard]] bool assign( const string_view text )
        {
            _text = string( text );
            return true;
        }
    };
} // namespace sw
