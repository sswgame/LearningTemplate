/**
 * @file PercentUtil.h
 * @brief URL 퍼센트 인코딩(RFC 3986 2.1)의 정본입니다. 쿼리 · 폼 · 경로 · 로그 이름 이스케이프가 모두 이것을 씁니다.
 * @details 쓰기는 `%XX` 를 대문자로 쓰고(RFC 3986 2.1 권고), 읽기는 대소문자를 가리지 않는다. 남길 글자 집합만 부르는 쪽이 고른다.
 *          언리얼 `FGenericPlatformHttp::UrlEncode` · Godot `String::uri_encode` 자리다. 글자 ↔ 니블은 `CharUtil` 이 정한다.
 */
#pragma once
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Foundation/CharUtil.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 읽을 때 `+` 를 어떻게 볼지입니다. 폼(application/x-www-form-urlencoded)만 공백으로 본다. */
    enum class PercentPlus : uint8
    {
        Literal,
        Space,
    };

    /** @brief 퍼센트 인코딩 쓰기 · 읽기 도우미입니다(전부 static). */
    struct SW_API PercentUtil
    {
        /** @brief 남길 글자를 고르는 판정입니다. true 인 글자는 그대로, 나머지는 `%XX` 로 쓴다. */
        using KeepPredicate = bool ( * )( utf8 ch );

        /** @brief RFC 3986 비예약 글자(`A-Za-z0-9-._~`)인지입니다. */
        [[nodiscard]] static constexpr bool isUnreserved( const utf8 ch ) noexcept { return CharUtil::isAlphaNumeric( ch ) || CharUtil::isAnyOf( ch, "-._~" ); }
        /** @brief 비예약 글자이거나 경로 구분자 `/` 인지입니다(경로를 통째로 실을 때). */
        [[nodiscard]] static constexpr bool isUnreservedOrSlash( const utf8 ch ) noexcept { return isUnreserved( ch ) || ch == '/'; }

        /** @brief @p text 를 @p inoutText 뒤에 붙입니다. @p isKept 가 false 인 바이트는 `%XX`(대문자)로 쓴다. */
        static void appendEncoded( string& inoutText, string_view text, KeepPredicate isKept = &isUnreserved );
        /** @brief 비밀이 실린 글(폼의 코드 · 어서션)을 지우는 버퍼에 바로 붙입니다. 중간 `string` 사본을 만들지 않는다. */
        static void appendEncoded( SecretBuffer& inoutBytes, string_view text, KeepPredicate isKept = &isUnreserved );
        /** @brief `appendEncoded` 를 새 글로 돌려줍니다. */
        [[nodiscard]] static string encode( string_view text, KeepPredicate isKept = &isUnreserved );

        /**
         * @brief `%XX` 를 풀어 @p outText 에 씁니다(대소문자 무관). `%` 뒤에 16진 두 글자가 없으면 false 이고 @p outText 는 비웁니다.
         * @details `%` 아닌 글자는 그대로 옮긴다. 푼 값이 NUL · 제어 문자여도 거절하지 않으니, 이름 · 경로로 쓰는 쪽이 따로 가린다.
         */
        [[nodiscard]] static bool decode( string_view text, string& outText, PercentPlus plus = PercentPlus::Literal );
    };
} // namespace sw
