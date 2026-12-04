/**
 * @file ServiceKeyUtil.h
 * @brief 서비스 저장소의 키와 레코드 바이트 도우미입니다. 고정 16자 16 진수(키 순서가 수 순서와 같다)와 레코드 문자열 쓰기, 읽기를 둡니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/GameFrameworkExports.h"

namespace sw
{
    class BitReader;
    class BitWriter;

    /** @brief 서비스 저장소 키 · 레코드 도우미입니다. */
    struct SW_GAME_API ServiceKeyUtil
    {
        /** @brief `appendHex64` 이 쓰는 자릿수입니다(uint64 는 16 진수 16자). 키에서 수 부분을 잘라 낼 때 씁니다. */
        static constexpr int32 kHexWidth = 16;

        /** @brief @p value 를 소문자 16 진수 16자로 붙입니다. 그래서 키 사전순이 수 순서와 같습니다. */
        static void appendHex64( string& outKey, uint64 value );
        /** @brief `appendHex64` 의 16자를 읽습니다. 형식이 틀리면 false 입니다. */
        [[nodiscard]] static bool parseHex64( string_view text, uint64& outValue );
        static string             makeHex64( uint64 value );
        /**
         * @brief 16진 두 칸 키 `<16자>/<16자>`(`ServiceKey` 의 "%x/%x")를 읽습니다. 모양이 다르면 false 이고 출력은 그대로입니다.
         * @details 저장소에서 읽은 키로 역색인 키를 만들 때 씁니다. 길이를 보지 않고 잘라 내면 깨진 레코드 하나가 범위 밖 읽기가 된다.
         */
        [[nodiscard]] static bool parseHexPair( string_view key, uint64& outFirst, uint64& outSecond );

        /** @brief 길이 + UTF-8 바이트를 씁니다. */
        static void writeString( BitWriter& outWriter, string_view text );
        /** @brief `writeString` 으로 쓴 것을 읽습니다. 길이가 @p maxSize 를 넘거나 모자라면 false 입니다. */
        [[nodiscard]] static bool readString( BitReader& reader, int32 maxSize, string& outText );
    };
} // namespace sw
