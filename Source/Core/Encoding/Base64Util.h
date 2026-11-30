/**
 * @file Base64Util.h
 * @brief Base64(RFC 4648) 쓰기 · 읽기입니다. 표준(`+/`, 채움 `=`)과 URL 안전(`-_`, 채움 없음: JWT · PKCE · 공유 코드) 둘을 지원합니다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief Base64 알파벳입니다. 쓸 때의 채움도 이것이 정한다(표준은 `=` 로 채우고 URL 안전은 채우지 않는다). */
    enum class Base64Alphabet : uint8
    {
        Standard, ///< `+/`, 채움 `=`
        URLSafe,  ///< `-_`, 채움 없음(RFC 4648 5)
    };

    /** @brief Base64 도우미입니다. */
    struct SW_API Base64Util
    {
        /** @brief @p alphabet 으로 씁니다. 채움은 알파벳이 정한다. */
        static string encode( const uint8* pData, size_t size, Base64Alphabet alphabet = Base64Alphabet::Standard );
        /** @brief @p alphabet 을 읽습니다(끝의 `=` 채움은 있어도 없어도 된다). 알파벳 밖 글자 · 남는 비트가 0 이 아니면 false 입니다. */
        [[nodiscard]] static bool decode( string_view text, vector<uint8>& outBytes, Base64Alphabet alphabet = Base64Alphabet::Standard );
    };
} // namespace sw
