/**
 * @file StableHash.h
 * @brief 저장 · 네트워크 · 쿠킹 · 결정성 상태로 나가는 해시입니다. 알고리즘은 FNV-1a 하나이고, 값은 빌드 · 플랫폼 · 실행마다 같다.
 * @details 한 번에 세는 함수는 `StableHash::bytes` · `StableHash::text` 둘이고, 여러 칸을 접는 빌더는 `StableHasher`(StableHasher.h)다.
 *          FNV 걸음은 비공개라 부르는 쪽이 다이제스트를 손으로 조립하지 않는다. 폭은 기본 64 비트이고 32 비트는 템플릿 인자(`text<uint32>`)로 고른다.
 *          값을 바꾸면 디스크의 산출물(팩 · DDC · 임포트 다이제스트)과 와이어 값이 갈라지므로 상수와 바이트 순서를 바꾸지 않는다.
 *          언리얼은 콘텐츠 다이제스트에 `FXxHash64` · `FBlake3` 를 쓴다. 에셋 10^5 개의 64 비트 충돌 확률은 약 3×10^-10 이라 FNV-1a 64 로 둔다.
 *          프로세스 안 컨테이너 키는 `LocalHash`, 깨짐 검사는 `Checksum` 이다.
 */
#pragma once
#include "Core/Foundation/CharUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"

#include <cmath>
#include <limits>

namespace sw
{
    /** @enum TextCase @brief 글을 해시할 때 ASCII 대소문자를 어떻게 볼지입니다. 기본값을 두지 않는다(이름 · 경로는 무시, 다이제스트는 철자 그대로라 부르는 쪽이 고른다). */
    enum class TextCase : uint8
    {
        Exact,      ///< 철자 그대로 섞는다(콘텐츠 · 설정 다이제스트)
        IgnoreCase, ///< ASCII 대문자를 소문자로 바꿔 섞는다(이름 · 경로 · 에셋 id)
    };

    class StableHasher;

    /**
     * @struct StableHash
     * @brief FNV-1a 로 바이트열 · 글을 한 번에 셉니다(전부 static). @p seed 에 앞 결과를 넘기면 이어 센다.
     */
    struct StableHash
    {
        /** @brief FNV-1a 64 비트 기저값입니다. 첫 씨앗이고, 빈 입력의 해시다. */
        static constexpr uint64 kSeed64 = 14695981039346656037ull;
        /** @brief FNV-1a 32 비트 기저값입니다. */
        static constexpr uint32 kSeed32 = 2166136261u;

        /**
         * @brief 바이트열의 해시입니다. 바이트를 낮은 주소부터 하나씩 섞는다.
         * @details 객체의 바이트가 곧 입력이라 패딩이 있는 구조체에는 쓰지 않는다. `float32*` · `float64*` 와 포인터 칸의 주소(`T**`)는 컴파일되지 않는다
         *          (실수는 `StableHasher::addValue` 가 -0 · NaN 을 맞춰 섞는다).
         *          빈틈: 실수 성분 구조체(float3 같은)의 주소는 형식으로 가려내지 못해 받는다. 결정성 해시에는 `StableHasher::addValue` 로 성분을 넣는다.
         */
        template <typename HashT = uint64, typename T>
        [[nodiscard]] static HashT bytes( const T* pData, const size_t byteCount, const std::common_type_t<HashT> seed = kSeed<HashT> ) noexcept
        {
            static_assert( kIsWidth<HashT>, "폭은 uint32 · uint64 둘이다" );
            static_assert( std::is_floating_point_v<std::remove_cv_t<T>> == false && std::is_pointer_v<std::remove_cv_t<T>> == false,
                           "실수는 StableHasher::addValue 로 -0 · NaN 을 맞춰 섞고, 포인터 값은 프로세스마다 달라 바이트로 섞지 않는다" );
            return rawBytes<HashT>( pData, byteCount, seed );
        }

        /**
         * @brief 정수 · 열거 값 하나의 바이트를 낮은 쪽부터 섞은 해시입니다. 상수식이라 컴파일 때 버전(와이어 버전 · 프로토콜 ID)에도 쓴다.
         * @details 리틀 엔디언에서 `bytes( &value, sizeof( value ) )` 와 같은 값이다. 실수는 -0 · NaN 정규화가 상수식으로 안 되어 `StableHasher::addValue` 로 넣는다.
         */
        template <typename HashT = uint64, typename T>
        [[nodiscard]] static constexpr HashT value( const T number, const std::common_type_t<HashT> seed = kSeed<HashT> ) noexcept
        {
            static_assert( kIsWidth<HashT>, "폭은 uint32 · uint64 둘이다" );
            static_assert( ( std::is_integral_v<T> && std::is_same_v<T, bool> == false ) || std::is_enum_v<T>, "bool 밖의 정수 · 열거 값만 받는다" );
            uint64 bits = 0;
            if constexpr ( std::is_enum_v<T> )
                bits = static_cast<uint64>( static_cast<std::make_unsigned_t<std::underlying_type_t<T>>>( number ) );
            else
                bits = static_cast<uint64>( static_cast<std::make_unsigned_t<T>>( number ) );
            HashT hash = seed;
            for ( size_t byteIndex = 0; byteIndex < sizeof( T ); ++byteIndex )
            {
                hash = step<HashT>( hash, static_cast<HashT>( bits & 0xFFu ) );
                bits >>= 8;
            }
            return hash;
        }

        /**
         * @brief 글(포인터 + 길이)의 해시입니다. 쿠킹 산출물 · 저장 · 네트워크의 문자열 키가 쓴다.
         * @details 문자는 CharT 의 부호 없는 짝 타입을 거친다. `char` 가 음수면(UTF-8 의 0x80 이상 바이트) 부호 확장된 값이 섞이고, `char` 의 부호 여부는
         *          구현 정의라 플랫폼이 바뀌면 해시가 달라진다(ARM 은 unsigned char 다). `uint8` 로 고정하지 않는 까닭은 `utf16` 으로도 불려서다. 고정하면
         *          넓은 문자가 하위 한 바이트로 잘려 상위 바이트만 다른 한글이 모두 같은 값이 된다.
         *          `TextCase::Exact` 의 `utf8` 글은 같은 바이트의 `bytes` 와 같은 값이다.
         */
        template <typename HashT = uint64, typename CharT>
        [[nodiscard]] static constexpr HashT text( const CharT* pStr, const size_t length, const TextCase textCase, const std::common_type_t<HashT> seed = kSeed<HashT> ) noexcept
        {
            static_assert( kIsWidth<HashT>, "폭은 uint32 · uint64 둘이다" );
            const bool bIgnoreCase = textCase == TextCase::IgnoreCase;
            HashT      hash        = seed;
            for ( size_t charIndex = 0; charIndex < length; ++charIndex )
            {
                const CharT c = bIgnoreCase ? CharUtil::toLower( pStr[charIndex] ) : pStr[charIndex];
                hash          = step<HashT>( hash, static_cast<HashT>( static_cast<std::make_unsigned_t<CharT>>( c ) ) );
            }
            return hash;
        }

        /** @brief 글(string · string_view · fixed_string 등 `data()` · `size()` 를 가진 형식)의 해시입니다. */
        template <typename HashT = uint64, typename StringType, typename = std::enable_if_t<std::is_class_v<StringType>>>
        [[nodiscard]] static constexpr HashT text( const StringType& str, const TextCase textCase, const std::common_type_t<HashT> seed = kSeed<HashT> ) noexcept
        {
            return text<HashT>( str.data(), str.size(), textCase, seed );
        }

    private:
        friend class StableHasher;

        template <typename HashT>
        static constexpr bool kIsWidth = std::is_same_v<HashT, uint32> || std::is_same_v<HashT, uint64>;
        template <typename HashT>
        static constexpr HashT kSeed = std::is_same_v<HashT, uint32> ? static_cast<HashT>( kSeed32 ) : static_cast<HashT>( kSeed64 );
        template <typename HashT>
        static constexpr HashT kPrime = std::is_same_v<HashT, uint32> ? static_cast<HashT>( 16777619u ) : static_cast<HashT>( 1099511628211ull );

        /** @brief FNV-1a 한 걸음입니다. @p hash 에 @p value 를 `xor` 한 뒤 소수를 곱한다. */
        template <typename HashT>
        [[nodiscard]] static constexpr HashT step( const HashT hash, const HashT value ) noexcept
        {
            return static_cast<HashT>( ( hash ^ value ) * kPrime<HashT> );
        }

        /** @brief 형식 검사를 마친 바이트열의 FNV-1a 걸음입니다(`bytes` · `StableHasher::addValue` 의 몸통). */
        template <typename HashT>
        [[nodiscard]] static HashT rawBytes( const void* pData, const size_t byteCount, HashT hash ) noexcept
        {
            const uint8* pByte = static_cast<const uint8*>( pData );
            for ( size_t index = 0; index < byteCount; ++index )
            {
                hash = step<HashT>( hash, pByte[index] );
            }
            return hash;
        }
    };
} // namespace sw
