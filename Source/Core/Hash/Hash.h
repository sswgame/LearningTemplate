/**
 * @file Hash.h
 * @brief 해시 입구 하나입니다. 한 번에 세는 `Hash::compute` 와 여러 칸을 차례로 접는 빌더 `Hasher` 둘뿐이다.
 * @details 기본 알고리즘은 FNV-1a 64 이고 값은 빌드 · 플랫폼 · 실행마다 같아 저장 · 네트워크 · 쿠킹에 그대로 써도 된다.
 *          다른 알고리즘은 템플릿 인자 `HashAlgorithm` 으로만 고른다. 32 비트 이름 해시(hashed_string · 와이어 버전)는 `FNV1a32`,
 *          형식이 CRC 를 요구하는 곳(PNG 청크 · 팩 블록 · 저장 봉투)은 `CRC32`, 프로세스 안 컨테이너 키 · 캐시 키는 `Local` 이다.
 *          반환 폭은 알고리즘이 정한다(`Hash::ValueType`).
 *          글은 대소문자를 어떻게 볼지(`TextCase`)를 늘 적는다. 기본값이 없어 이름 · 경로(무시)와 다이제스트(철자 그대로)가 섞이지 않는다.
 *          값을 바꾸면 디스크의 산출물(팩 · DDC · 임포트 다이제스트)과 와이어 값이 갈라지므로 상수와 바이트 순서를 바꾸지 않는다.
 *          언리얼은 비영속 `GetTypeHash` · `HashCombineFast` 와 영속 `FXxHash64` · `FCrc` 를 입구 이름으로 나눈다. 여기서는 그 구분을 알고리즘 값
 *          (`Local` 과 나머지)으로 흡수해, 부르는 쪽은 이 함수 하나와 알고리즘 인자만 고른다. 컨테이너 기본 해시 `DefaultHash` 도 `Local` 을 부른다.
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/RandomMix.h" // 황금비 곱 · boost hash_combine 식(`Local`)

#include <cmath>
#include <limits>

namespace sw
{
    // Hasher::add 가 받는 칸 형식. 정의(String/Name)는 이 층 위라 앞선 선언만 둔다.
    class hashed_string;

    /** @enum HashAlgorithm @brief `Hash::compute` 의 알고리즘입니다. 기본은 FNV1a64 이고, 나머지는 형식이 요구할 때만 고른다. */
    enum class HashAlgorithm : uint8
    {
        FNV1a64, ///< 기본. 저장 · 네트워크 · 쿠킹 키
        FNV1a32, ///< 32 비트 이름 해시(hashed_string · 이벤트 형식 id · 와이어 버전)
        CRC32,   ///< IEEE 802.3 CRC32(다항식 0xEDB88320). 바이트열만 받는다
        Local,   ///< 프로세스 안 컨테이너 키 · 캐시 키(값마다 곱셈 한 번 + boost hash_combine). 구현 · 빌드마다 값이 달라도 되는 곳만 쓰고 디스크 · 네트워크 · 쿠킹에 저장하지 않는다
    };

    class Hasher;

    /**
     * @class DefaultHash
     * @brief 해시 컨테이너의 기본 해시입니다(std::hash 자리). 키에 `computeHash() const` 가 있으면 그것을, 정수 · 열거형 · 포인터는
     *        `Hash::compute<HashAlgorithm::Local>`(파일 아래 특수화)를, 그 밖에는 `std::hash<Key>` 를 씁니다.
     * @details `std::hash<Key>` 를 상속하므로 그 특수화가 가진 이종 키 오버로드가 그대로 남습니다.
     *          문자열 키(`sw::string` · `sw::wstring`)는 `Core/Container/string.h` 의 `DefaultHash` 특수화가 기준입니다(표준 해시에는
     *          `string_view` 오버로드가 없어 이종 조회가 안 된다).
     *          `computeHash` 쪽은 같은 키 타입만 받습니다. 이종 조회가 필요하면 그 키의 `DefaultHash` 특수화를 둡니다.
     *          키 구조체마다 `XxxKeyHash` 구조체를 따로 만들지 않는다. 여러 칸을 섞는 `computeHash()` 본문은 `Hash::compute<HashAlgorithm::Local>( _a, _b )` 한 줄이다.
     *          컨테이너 층(Core/Container)에 두지 않는 까닭: `Local` 이 값마다 이 해시를 불러 해시 층(0 층)에 있어야 한다.
     */
    template <typename Key, typename = void>
    struct DefaultHash : std::hash<Key>
    {
    };

    /** @brief `computeHash() const` 가 정수를 돌려주는 키의 기본 해시입니다. */
    template <typename Key>
    struct DefaultHash<Key, std::enable_if_t<std::is_integral_v<decltype( std::declval<const Key&>().computeHash() )>>>
    {
        /** @brief 키의 `computeHash()` 를 돌려줍니다. */
        [[nodiscard]] size_t operator()( const Key& key ) const noexcept( noexcept( key.computeHash() ) ) { return static_cast<size_t>( key.computeHash() ); }
    };

    /** @brief CRC32 바이트 표입니다. `Hash::compute<HashAlgorithm::CRC32>` 가 쓰고, 컴파일 타임에 한 번 만든다(`Hash` 안에 두면 클래스가 끝나기 전이라 상수식으로 못 만든다). */
    struct CRC32Table
    {
        static constexpr uint32 kPolynomial  = 0xEDB88320u; ///< IEEE 802.3 다항식(비트를 뒤집은 꼴)
        static constexpr uint32 kEntryCount  = 256;         ///< 바이트 값마다 한 칸
        static constexpr uint32 kBitsPerByte = 8;

        uint32 _arr[kEntryCount]{};

        static constexpr CRC32Table make() noexcept
        {
            CRC32Table table{};
            for ( uint32 index = 0; index < kEntryCount; ++index )
            {
                uint32 crc = index;
                for ( uint32 bitIndex = 0; bitIndex < kBitsPerByte; ++bitIndex )
                {
                    crc = ( crc & 1u ) != 0 ? ( ( crc >> 1 ) ^ kPolynomial ) : ( crc >> 1 );
                }
                table._arr[index] = crc;
            }
            return table;
        }
    };

    /**
     * @struct Hash
     * @brief 바이트열 · 글 · 정수 값 하나를 한 번에 셉니다(전부 static).
     * @details 앞 결과를 씨앗으로 넘기는 입구는 없다. 여러 칸은 `Hasher` 로 접는다(글 · 글 목록은 길이를 함께 넣어 {"AB","C"} 와 {"A","BC"} 가 갈린다).
     *          씨앗을 열어 두면 칸 사이에 길이를 넣을지를 부르는 쪽마다 정하게 되어 경계 결함이 되풀이됐다.
     */
    struct SW_API Hash
    {
        /** @brief 알고리즘 @p Algorithm 의 결과 형식입니다. FNV1a64 · Local 이 64 비트다. */
        template <HashAlgorithm Algorithm>
        using ValueType = std::conditional_t<Algorithm == HashAlgorithm::FNV1a64 || Algorithm == HashAlgorithm::Local, uint64, uint32>;

        /** @brief FNV-1a 64 비트 기저값입니다. 첫 씨앗이고, 빈 입력의 해시다. */
        static constexpr uint64 kSeed64 = 14695981039346656037ull;
        /** @brief FNV-1a 32 비트 기저값입니다. */
        static constexpr uint32 kSeed32 = 2166136261u;

        /** @brief @p T 의 성분 형식입니다. 벡터 · 쿼터니언처럼 `ComponentType` 별칭을 둔 형식은 그 별칭이고, 그 밖은 @p T 자신이다. */
        template <typename T, typename = void>
        struct ComponentOf
        {
            using Type = T;
        };
        template <typename T>
        struct ComponentOf<T, std::void_t<typename T::ComponentType>>
        {
            using Type = typename T::ComponentType;
        };

        /**
         * @brief 바이트열 FNV 해시가 받는 형식이면 true 입니다. 같은 값이 늘 같은 바이트인 형식(정수 · 열거 · 패딩 없는 정수 구조체)이고 포인터가 아니다.
         * @details `std::has_unique_object_representations` 는 실수와 실수 칸 · 패딩이 있는 구조체에서 false 다. `void` 도 false 라 바이트는 `uint8*` 로 넘긴다.
         *          실수 성분 표지(`ComponentType`)도 따로 본다. 벡터 저장을 SIMD 형식(`__m128`)으로 바꾸면 표준 판정이 컴파일러마다 갈려서다.
         */
        template <typename T>
        static constexpr bool kHasUniqueBytes = std::has_unique_object_representations_v<T> && std::is_pointer_v<T> == false &&
                                                std::is_floating_point_v<typename ComponentOf<T>::Type> == false;

        /**
         * @brief 바이트열의 해시입니다. 바이트를 낮은 주소부터 하나씩 섞는다.
         * @details FNV 는 같은 값이 같은 바이트인 형식(`kHasUniqueBytes`)만 받는다. 실수 · 실수 성분 구조체(float3 · quaternion)는 -0/+0 과 NaN 비트가,
         *          패딩이 있는 구조체는 채움 바이트가 값과 무관하게 해시를 가르므로 컴파일되지 않는다. 그런 형식은 `Hasher::add` 로 칸마다 넣는다.
         *          포인터 칸의 주소(`T**`)도 받지 않는다(값이 프로세스마다 다르다). CRC32 는 깨짐 검사라 바이트를 가리지 않는다. 빈 입력 · 널은 빈 입력의 해시다.
         */
        template <HashAlgorithm Algorithm                                                                                                                 = HashAlgorithm::FNV1a64, typename T,
                  std::enable_if_t<Algorithm != HashAlgorithm::Local && (Algorithm == HashAlgorithm::CRC32 || kHasUniqueBytes<std::remove_cv_t<T>>), int> = 0>
        [[nodiscard]] static ValueType<Algorithm> compute( const T* pData, const size_t byteCount ) noexcept
        {
            if constexpr ( Algorithm == HashAlgorithm::CRC32 )
            {
                if ( pData == nullptr || byteCount == 0 )
                    return 0;
                const uint8* pByte = reinterpret_cast<const uint8*>( pData );
                uint32       crc   = ~uint32{ 0 };
                for ( size_t byteIndex = 0; byteIndex < byteCount; ++byteIndex )
                {
                    crc = ( crc >> 8 ) ^ kCRC32Table._arr[( crc ^ pByte[byteIndex] ) & 0xFFu];
                }
                return ~crc;
            }
            else
            {
                return rawBytes<ValueType<Algorithm>>( pData, byteCount, kSeed<Algorithm> );
            }
        }

        /**
         * @brief 글(포인터 + 길이)의 해시입니다. 쿠킹 산출물 · 저장 · 네트워크의 문자열 키가 쓴다.
         * @details 문자는 CharT 의 부호 없는 짝 타입을 거친다. `char` 가 음수면(UTF-8 의 0x80 이상 바이트) 부호 확장된 값이 섞이고, `char` 의 부호 여부는
         *          구현 정의라 플랫폼이 바뀌면 해시가 달라진다(ARM 은 unsigned char 다). `uint8` 로 고정하지 않는 까닭은 `utf16` 으로도 불려서다. 고정하면
         *          넓은 문자가 하위 한 바이트로 잘려 상위 바이트만 다른 한글이 모두 같은 값이 된다.
         *          `TextCase::Exact` 의 `utf8` 글은 같은 바이트의 바이트열 해시와 같은 값이다.
         */
        template <HashAlgorithm Algorithm = HashAlgorithm::FNV1a64, typename CharT, std::enable_if_t<Algorithm != HashAlgorithm::Local, int> = 0>
        [[nodiscard]] static constexpr ValueType<Algorithm> compute( const CharT* pStr, const size_t length, const TextCase textCase ) noexcept
        {
            static_assert( Algorithm != HashAlgorithm::CRC32, "CRC32 는 바이트열 깨짐 검사만 한다" );
            return hashCombineText<ValueType<Algorithm>>( pStr, length, textCase, kSeed<Algorithm> );
        }

        /** @brief 글(string · string_view · fixed_string 등 `data()` · `size()` 를 가진 형식)의 해시입니다. */
        template <HashAlgorithm Algorithm = HashAlgorithm::FNV1a64, typename StringType, std::enable_if_t<std::is_class_v<StringType> && Algorithm != HashAlgorithm::Local, int> = 0>
        [[nodiscard]] static constexpr ValueType<Algorithm> compute( const StringType& str, const TextCase textCase ) noexcept
        {
            return compute<Algorithm>( str.data(), str.size(), textCase );
        }

        /**
         * @brief 정수 · 열거 값 하나의 바이트를 낮은 쪽부터 섞은 해시입니다. 상수식이라 컴파일 때 버전(와이어 버전 · 프로토콜 ID)에도 쓴다.
         * @details 리틀 엔디언에서 `compute( &value, sizeof( value ) )` 와 같은 값이다. 실수는 -0 · NaN 정규화가 상수식으로 안 되어 `Hasher::add` 로 넣는다.
         */
        template <HashAlgorithm Algorithm                                                                                                                            = HashAlgorithm::FNV1a64, typename T,
                  std::enable_if_t<( ( std::is_integral_v<T> && std::is_same_v<T, bool> == false ) || std::is_enum_v<T> ) && Algorithm != HashAlgorithm::Local, int> = 0>
        [[nodiscard]] static constexpr ValueType<Algorithm> compute( const T number ) noexcept
        {
            static_assert( Algorithm != HashAlgorithm::CRC32, "CRC32 는 바이트열 깨짐 검사만 한다" );
            return hashCombineNumber<ValueType<Algorithm>>( number, kSeed<Algorithm> );
        }

        /**
         * @brief 형식 @p T 마다 다른 키입니다. 이 함수 서명(컴파일러가 형식 이름을 적는다)의 FNV-1a 64 해시라 상수식입니다.
         * @details 서비스 칸 조회(`SubsystemCollection`) · 형식 지운 값의 형식 확인(`TaskValue`) · 되돌리기 처리기 열쇠(`UndoStepFunction`)가 쓴다.
         *          함수 정적 지역의 주소로 가르지 않는 까닭은 게임 · 에디터 모듈이 DLL 이라 같은 형식도 모듈마다 주소가 달라서다. 서명 글은 한 빌드 안에서 모듈과 무관하다.
         *          `T` 와 `const T` 는 다른 키다. 서명 글은 컴파일러 · 빌드마다 달라 다른 빌드가 읽는 파일 · 네트워크에 싣지 않는다(언리얼 `TTypeHash`, EnTT `type_hash` 와 같은 자리).
         */
        template <typename T>
        [[nodiscard]] static constexpr uint64 computeTypeKey() noexcept
        {
            return compute( SW_FUNCTION_SIGNATURE, sizeof( SW_FUNCTION_SIGNATURE ) - 1, TextCase::Exact );
        }

        /** @brief 64 비트 해시 글의 자리 수입니다. 쓰는 쪽은 `HexUtil::encodeUint64`(소문자, 접두어 없음)다. */
        static constexpr size_t kTextDigitCount = 16;

        /**
         * @brief 16 자리 16 진 글을 해시 값으로 읽습니다. 자리 수가 16 이 아니거나 16 진이 아닌 글자가 있으면 false 이고 @p outHash 는 그대로입니다. 대문자도 받는다.
         * @details 글을 만드는 쪽은 `string` 을 돌려주므로 이 층(문자열 형식보다 아래) 대신 `HexUtil::encodeUint64` 에 있다.
         */
        [[nodiscard]] static constexpr bool tryParseText( const string_view text, uint64& outHash ) noexcept
        {
            return text.size() == kTextDigitCount && CharUtil::tryParseHexFixed( text, outHash );
        }

        /**
         * @brief 프로세스 안 키 해시(`HashAlgorithm::Local`)입니다. 값 하나면 그 값의 키 해시(`DefaultHash` 와 같은 값)이고, 여럿이면 값마다 키 해시를 낸 뒤 차례로 섞는다.
         * @details 정수 · 열거형 · 포인터는 황금비 곱 한 번, 그 밖은 `DefaultHash`(`computeHash()` · 문자열 특수화 · `std::hash`)다. 섞기는 boost `hash_combine` 의 64 비트 식이고
         *          값을 넣는 순서가 해시의 일부다. 앞 결과에 이어 섞을 때는 그 결과를 첫 값으로 넘긴다(`hash = compute<HashAlgorithm::Local>( hash, value )`).
         *          값마다 키 해시 하나로 줄인 뒤 섞으므로 글 · 벡터를 여럿 넣어도 칸 경계가 섞이지 않는다.
         *          `std::hash` 가 구현마다 달라 이 값은 저장 · 네트워크 · 쿠킹에 쓰지 않는다(FNV1a64 · `Hasher`).
         */
        template <HashAlgorithm Algorithm, typename TFirst, typename... TRest>
        [[nodiscard]] static std::enable_if_t<Algorithm == HashAlgorithm::Local, uint64> compute( const TFirst& first, const TRest&... rest )
        {
            if constexpr ( sizeof...( TRest ) == 0 )
            {
                return localKey( first );
            }
            else
            {
                uint64 hash = RandomMix::deriveSeed( 0, localKey( first ) );
                ( ( hash = RandomMix::deriveSeed( hash, localKey( rest ) ) ), ... );
                return hash;
            }
        }

    private:
        friend class Hasher;

        /** @brief 값 하나의 `Local` 키 해시입니다. 정수 · 열거형 · 포인터는 황금비를 곱하고 바이트 순서를 뒤집는다(이유는 `DefaultHash` 정수 특수화). */
        template <typename T>
        [[nodiscard]] static uint64 localKey( const T& value )
        {
            constexpr bool kIsScalarKey = std::is_integral_v<T> || std::is_enum_v<T> || std::is_pointer_v<T>;
            if constexpr ( kIsScalarKey )
            {
                uint64 wide = 0;
                if constexpr ( std::is_pointer_v<T> )
                    wide = static_cast<uint64>( reinterpret_cast<uintptr_t>( value ) );
                else if constexpr ( std::is_enum_v<T> )
                    wide = static_cast<uint64>( static_cast<std::underlying_type_t<T>>( value ) );
                else
                    wide = static_cast<uint64>( value );
                const uint64 product = wide * RandomMix::kGoldenRatio64;
#if defined( __GNUC__ ) || defined( __clang__ )
                return __builtin_bswap64( product );
#else
                return _byteswap_uint64( product ); // <cstdlib>(StdHeaders.h) 가 선언한다
#endif
            }
            else
            {
                return static_cast<uint64>( DefaultHash<T>{}( value ) );
            }
        }

        static constexpr CRC32Table kCRC32Table = CRC32Table::make();

        /** @brief 알고리즘마다의 첫 씨앗입니다. CRC32 는 앞 결과 0(빈 입력)에서 시작한다. */
        // NOLINTBEGIN(google-readability-casting, modernize-avoid-c-style-cast): 오탐 — 변수 템플릿 인스턴스에서 열거 형식 인자가 `(HashAlgorithm)n` 으로 펼쳐진 것을 C 캐스트로 본다
        template <HashAlgorithm Algorithm>
        static constexpr ValueType<Algorithm> kSeed = Algorithm == HashAlgorithm::FNV1a64 ? static_cast<ValueType<Algorithm>>( kSeed64 )
                                                    : Algorithm == HashAlgorithm::FNV1a32 ? static_cast<ValueType<Algorithm>>( kSeed32 )
                                                                                          : ValueType<Algorithm>{ 0 };
        // NOLINTEND(google-readability-casting, modernize-avoid-c-style-cast)
        template <typename HashT>
        static constexpr HashT kPrime = std::is_same_v<HashT, uint32> ? static_cast<HashT>( 16777619u ) : static_cast<HashT>( 1099511628211ull );

        /** @brief FNV-1a 한 걸음입니다. @p hash 에 @p value 를 `xor` 한 뒤 소수를 곱한다. */
        template <typename HashT>
        [[nodiscard]] static constexpr HashT step( const HashT hash, const HashT value ) noexcept
        {
            return static_cast<HashT>( ( hash ^ value ) * kPrime<HashT> );
        }

        /** @brief 글자를 @p hash 에 이어 접습니다(글 `compute` · `Hasher::add` 의 몸통). 길이는 넣지 않으니 여러 칸은 `Hasher::add` 가 길이를 앞에 둔다. */
        template <typename HashT, typename CharT>
        [[nodiscard]] static constexpr HashT hashCombineText( const CharT* pStr, const size_t length, const TextCase textCase, HashT hash ) noexcept
        {
            const bool bIgnoreCase = textCase == TextCase::IgnoreCase;
            for ( size_t charIndex = 0; charIndex < length; ++charIndex )
            {
                const CharT c = bIgnoreCase ? CharUtil::toLower( pStr[charIndex] ) : pStr[charIndex];
                hash          = step<HashT>( hash, static_cast<HashT>( static_cast<std::make_unsigned_t<CharT>>( c ) ) );
            }
            return hash;
        }

        /** @brief 정수 · 열거 값의 바이트를 낮은 쪽부터 @p hash 에 이어 접습니다. 리틀 엔디언의 바이트열 걸음과 같은 값이고 상수식이다. */
        template <typename HashT, typename T>
        [[nodiscard]] static constexpr HashT hashCombineNumber( const T number, HashT hash ) noexcept
        {
            uint64 bits = 0;
            if constexpr ( std::is_enum_v<T> )
                bits = static_cast<uint64>( static_cast<std::make_unsigned_t<std::underlying_type_t<T>>>( number ) );
            else
                bits = static_cast<uint64>( static_cast<std::make_unsigned_t<T>>( number ) );
            for ( size_t byteIndex = 0; byteIndex < sizeof( T ); ++byteIndex )
            {
                hash = step<HashT>( hash, static_cast<HashT>( bits & 0xFFu ) );
                bits >>= 8;
            }
            return hash;
        }

        /** @brief 형식 검사를 마친 바이트열의 FNV-1a 걸음입니다(바이트열 `compute` · `Hasher::add` 의 몸통). */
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

    /**
     * @brief 정수 · 열거형 · 포인터 키의 기본 해시입니다. `Hash::compute<HashAlgorithm::Local>` 의 값 하나 판(황금비 곱셈 한 번 뒤 바이트 순서 뒤집기, 피보나치 해싱)이다.
     * @details `std::hash` 는 구현마다 다르다. MSVC 는 바이트마다 FNV-1a 를 돌고(8 바이트 키면 곱셈 여덟 번), libstdc++ · libc++ 는 항등이라
     *          std 구성의 2 의 거듭제곱 버킷(MSVC `unordered_map` 은 아래 비트를 마스크로 자른다)에서 8 바이트 정렬 포인터가 버킷 여덟 개 중 하나에 몰린다.
     *          곱은 위쪽 비트일수록 키의 모든 비트를 섞으므로 바이트를 뒤집어 맨 위 바이트를 맨 아래로 내린다. 위아래 32 비트를 맞바꾸면 아래 비트가 곱의
     *          32 번째 비트 근처라 덜 섞인다(황금비의 아래 32 비트가 약 0.497 · 2^32 여서 8 바이트 간격 포인터 64 개가 버킷 여덟 개 중 두셋에, 연속 정수
     *          65536 개가 버킷 65536 개 중 12 % 에 몰린다). xor 로 접지 않는 까닭은 자체 해시 표가 해시를 다시 `lo ^ hi` 로 접어 태그로 쓰기 때문이다
     *          (`DenseHashTable::makeTag`). xor 로 접어 두면 태그에서 위쪽 절반이 지워져 위 32 비트만 다른 키가 한 태그로 모인다.
     *          32 비트 `size_t` 에서는 곱의 위쪽 네 바이트를 뒤집은 값이다.
     */
    template <typename Key>
    struct DefaultHash<Key, std::enable_if_t<std::is_integral_v<Key> || std::is_enum_v<Key> || std::is_pointer_v<Key>>>
    {
        [[nodiscard]] size_t operator()( const Key key ) const noexcept { return static_cast<size_t>( Hash::compute<HashAlgorithm::Local>( key ) ); }
    };

    /**
     * @class Hasher
     * @brief 여러 칸을 차례로 접어 `Hash::compute` 와 같은 FNV-1a 64 값을 쌓는 빌더입니다(add · finish). 값을 넣는 순서가 해시의 일부다.
     * @details 결정성 상태 해시(`Component::hashCombineState` · 시뮬레이션 `computeStateHash`)와 다이제스트가 함께 쓴다.
     *          실수는 -0.0 을 +0.0 으로, NaN 을 한 비트 패턴으로 바꿔 접는다. 같은 값이 프로세스마다 다른 비트(부호 있는 0 · NaN 페이로드)로 나와 해시만 갈리는 일을 막는다.
     *          32 비트 와이어(잠금 걸음 체크섬 · 와이어 버전 · 패킷 체크섬)에는 이 값의 아래 32 비트를 보낸다. 언리얼 `FBlake3`(Update · Finalize) · Godot `HashingContext` 자리다.
     *          정수 · 열거 · 글 `add` 와 `finish` 는 상수식이라 컴파일 때 버전(`NetWireVersion::combine`)도 이것으로 센다. `add` 는 자신을 돌려줘 한 식으로 이을 수 있다.
     */
    class Hasher
    {
    public:
        constexpr Hasher() = default;
        /** @brief 앞 빌더의 `finish()` 값 @p state 에서 이어 접습니다(조각으로 읽는 스트림 · 저장해 둔 중간 상태). */
        constexpr explicit Hasher( const uint64 state )
            : _hash{ state }
        {
        }

        /**
         * @brief 직렬화한 상태 바이트처럼 이미 바이트열인 것을 접습니다. 길이는 넣지 않는다(조각으로 나눠 넣어도 이은 바이트열과 같은 값). 실수를 정규화하지 않으니 값 하나는 값 `add` 로 넣는다.
         * @details `const uint8*` 만 받는다. `add( &floatValue, 4 )` 나 구조체 주소는 `const uint8*` 로 바뀌지 않아 컴파일되지 않으므로 -0 · NaN 이 비트째 접히지 않는다.
         */
        Hasher& add( const uint8* pData, const size_t byteCount )
        {
            _hash = Hash::rawBytes<uint64>( pData, byteCount, _hash );
            return *this;
        }

        /** @brief 글을 길이와 함께 접습니다. 길이를 앞에 두어 이웃 칸과 경계가 섞이지 않는다. `TextCase::IgnoreCase` 는 ASCII 소문자로 맞춘 바이트를 접는다. */
        template <typename StringType, std::enable_if_t<std::is_class_v<StringType>, int> = 0>
        constexpr Hasher& add( const StringType& text, const TextCase textCase )
        {
            add( static_cast<uint32>( text.size() ) );
            _hash = Hash::hashCombineText<uint64>( text.data(), text.size(), textCase, _hash );
            return *this;
        }

        /**
         * @brief 글 목록(define 목록 같은)을 개수와 함께, 글마다 길이를 앞에 두고 받은 차례로 접습니다. 글 목록의 해시는 이것 하나로 센다.
         * @details 구분 없이 이어 붙이면 {"AB","C"} 와 {"A","BC"} 가 같은 값이 된다. 차례를 정하는(정렬 · 정규화) 것은 부르는 쪽이다.
         */
        template <typename ListType>
        Hasher& addEach( const ListType& listText, const TextCase textCase )
        {
            add( static_cast<uint32>( listText.size() ) );
            for ( const auto& text : listText )
            {
                add( text, textCase );
            }
            return *this;
        }

        /**
         * @brief 이름 하나를 `add( name.view(), TextCase::IgnoreCase )` 로 접습니다. 글에서 이름으로 바뀌는 암시 변환은 받지 않는다.
         * @details 이름은 대소문자를 무시해 같다(2026-11-29 규칙). 이름 찾기용 해시(`hashed_string::getHash`, 32 비트)는 섞지 않는다.
         */
        template <typename TName, std::enable_if_t<std::is_same_v<TName, hashed_string>, int> = 0>
        Hasher& add( const TName& name ) // 템플릿인 까닭: 몸통이 hashed_string 의 완전한 정의를 쓰는데 정의는 이 층 위다(부르는 곳에서 펼친다)
        {
            return add( name.view(), TextCase::IgnoreCase );
        }

        /**
         * @brief 정수 · 열거 · bool 값 하나를 접습니다. 구조체는 받지 않는다(패딩 바이트가 해시에 들어가므로 칸마다 넣는다).
         * @details 바이트를 낮은 쪽부터 접어 리틀 엔디언의 `add( &value, sizeof( value ) )` 와 같은 값이고 상수식이다.
         */
        template <typename T, std::enable_if_t<std::is_integral_v<T> || std::is_enum_v<T>, int> = 0>
        constexpr Hasher& add( const T value )
        {
            if constexpr ( std::is_same_v<T, bool> )
                _hash = Hash::hashCombineNumber<uint64>( static_cast<uint8>( value ), _hash );
            else
                _hash = Hash::hashCombineNumber<uint64>( value, _hash );
            return *this;
        }

        /** @brief 실수 값 하나를 -0 은 +0 으로, NaN 은 한 비트 패턴으로 맞춰 접습니다. */
        template <typename T, std::enable_if_t<std::is_floating_point_v<T>, int> = 0>
        Hasher& add( const T value )
        {
            static_assert( std::is_same_v<T, float32> || std::is_same_v<T, float64>, "float32 · float64 밖의 실수는 정규화 규칙이 없다" );
            T normalized = value == T( 0 ) ? T( 0 ) : value;
            if ( std::isnan( value ) )
                normalized = std::numeric_limits<T>::quiet_NaN();
            _hash = Hash::rawBytes<uint64>( &normalized, sizeof( T ), _hash );
            return *this;
        }

        /**
         * @brief 벡터 · 쿼터니언(`ComponentType` · `kComponentCount` 를 둔 형식)을 `_x` 부터 성분마다 값 `add` 로 접습니다.
         * @details 언리얼 `GetTypeHash( FVector )` 가 성분마다 섞는 것과 같은 자리다. 실수 성분은 값 `add` 가 -0 · NaN 을 맞춘다.
         */
        template <typename V, typename = typename V::ComponentType>
        Hasher& add( const V& value )
        {
            static_assert( V::kComponentCount >= 2 && V::kComponentCount <= 4, "성분은 _x · _y · _z · _w 넷까지다" );
            add( value._x );
            add( value._y );
            if constexpr ( V::kComponentCount >= 3 )
                add( value._z );
            if constexpr ( V::kComponentCount == 4 )
                add( value._w );
            return *this;
        }

        /** @brief 지금까지 접은 해시입니다. 빌더는 그대로라 더 접을 수 있다. */
        [[nodiscard]] constexpr uint64 finish() const { return _hash; }

    private:
        uint64 _hash{ Hash::kSeed64 };
    };
} // namespace sw
