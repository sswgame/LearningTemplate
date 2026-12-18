/**
 * @file ServiceKeyUtil.h
 * @brief 서비스 저장소의 키와 레코드 바이트 도우미입니다. 고정 16자 16 진수(키 순서가 수 순서와 같다)와 레코드 문자열 쓰기, 읽기를 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    class BitReader;
    class BitWriter;

    /** @brief 서비스 저장소 키 · 레코드 도우미입니다. */
    struct SW_GAME_API ServiceKeyUtil
    {
        /** @brief `appendHex64` 이 쓰는 자릿수입니다(uint64 는 16 진수 16자). */
        static constexpr int32 kHexWidth = 16;
        /** @brief `appendHex32` 이 쓰는 자릿수입니다(uint32 는 16 진수 8자). */
        static constexpr int32 kHex32Width = 8;

        /** @brief @p value 를 소문자 16 진수 16자로 붙입니다. 그래서 키 사전순이 수 순서와 같습니다. */
        static void appendHex64( string& outKey, uint64 value );
        /** @brief `appendHex64` 의 16자를 읽습니다. 형식이 틀리면 false 이고 출력은 그대로입니다. */
        [[nodiscard]] static bool parseHex64( string_view text, uint64& outValue );
        static string             makeHex64( uint64 value );
        /** @brief @p value 를 소문자 16 진수 8자로 붙입니다(`ServiceKey` 의 "%h"). */
        static void appendHex32( string& outKey, uint32 value );
        /** @brief `appendHex32` 의 8자를 읽습니다. 형식이 틀리면 false 이고 출력은 그대로입니다. */
        [[nodiscard]] static bool parseHex32( string_view text, uint32& outValue );
        /**
         * @brief 접두어 범위의 끝(제외)입니다. 키는 ASCII(키 규칙)라 @p prefix 뒤에 0x7F 를 붙이면 그 접두어로 시작하는 모든 키보다 큽니다.
         * @details 저장소 구현(메모리 · SQL)과 로컬 SQL 백엔드가 `[prefix, upper)` 범위 조회에 함께 쓴다. 키 규칙이 바뀌면 여기 하나를 고친다.
         */
        static string makePrefixUpperBound( string_view prefix );

        /** @brief 길이 + UTF-8 바이트를 씁니다. */
        static void writeString( BitWriter& outWriter, string_view text );
        /** @brief `writeString` 으로 쓴 것을 읽습니다. 길이가 @p maxSize 를 넘거나 모자라면 false 입니다. */
        [[nodiscard]] static bool readString( BitReader& reader, int32 maxSize, string& outText );
    };
} // namespace sw
