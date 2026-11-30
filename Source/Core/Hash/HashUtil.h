/**
 * @file HashUtil.h
 * @brief 해시 · 씨앗을 섞는 상수(황금비 · splitmix64 · FNV-1a)와 도우미, 해시 컨테이너의 기본 해시 `DefaultHash` 입니다.
 * @details 같은 상수를 파일마다 16 진 리터럴로 다시 적지 않는다. 값을 바꾸면 프로세스 밖으로 나가는
 *          해시(네트워크 비교 · 쿠킹 산출물)가 갈라지므로 여기 값은 바꾸지 않는다.
 *          키 구조체마다 `XxxKeyHash` 구조체를 따로 만들지 않는다. 키에 `computeHash() const` 를 두면 `sw::unordered_map` · `sw::unordered_set`
 *          의 기본 해시(`DefaultHash`)가 그것을 부르고, 여러 칸을 섞는 본문은 `HashUtil::makeHash( _a, _b )` 한 줄이다.
 */
#pragma once
#include "Core/Foundation/CharUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"

#include <cmath>
#include <limits>

namespace sw
{
    /**
     * @class DefaultHash
     * @brief 해시 컨테이너의 기본 해시입니다. 키에 `computeHash() const` 가 있으면 그것을, 정수 · 열거형 · 포인터는 곱셈 한 번(파일 아래 특수화)을, 그 밖에는 `std::hash<Key>` 를 씁니다.
     * @details `std::hash<Key>` 를 상속하므로 그 특수화가 가진 이종 키 오버로드가 그대로 남습니다.
     *          문자열 키(`sw::string` · `sw::wstring`)는 `Core/Container/string.h` 의 `DefaultHash` 특수화가 기준입니다(표준 해시에는
     *          `string_view` 오버로드가 없어 이종 조회가 안 된다).
     *          `computeHash` 쪽은 같은 키 타입만 받습니다. 이종 조회가 필요하면 그 키의 `DefaultHash` 특수화를 둡니다.
     */
    template <typename Key, typename = void>
    struct DefaultHash : std::hash<Key>
    {
    };
} // namespace sw

namespace sw
{
    /** @brief `computeHash() const` 가 정수를 돌려주는 키의 기본 해시입니다. */
    template <typename Key>
    struct DefaultHash<Key, std::enable_if_t<std::is_integral_v<decltype( std::declval<const Key&>().computeHash() )>>>
    {
        /** @brief 키의 `computeHash()` 를 돌려줍니다. */
        [[nodiscard]] size_t operator()( const Key& key ) const noexcept( noexcept( key.computeHash() ) ) { return static_cast<size_t>( key.computeHash() ); }
    };
} // namespace sw

namespace sw
{
    /** @brief CRC32(IEEE 802.3, 다항식 0xEDB88320) 바이트 표입니다. `HashUtil::computeCRC32` 가 쓰고, 표는 컴파일 타임에 한 번 만든다. */
    struct CRC32Table
    {
        uint32 _arr[256]{};

        static constexpr CRC32Table make() noexcept
        {
            CRC32Table table{};
            for ( uint32 index = 0; index < 256; ++index )
            {
                uint32 crc = index;
                for ( uint32 bitIndex = 0; bitIndex < 8; ++bitIndex )
                {
                    crc = ( crc & 1u ) != 0 ? ( ( crc >> 1 ) ^ 0xEDB88320u ) : ( crc >> 1 );
                }
                table._arr[index] = crc;
            }
            return table;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct HashUtil
     * @brief 해시 섞기 상수와 함수입니다(전부 static).
     */
    struct HashUtil
    {
        /** @brief 2^64 / φ 입니다. 피보나치 해싱 · splitmix64 걸음 · 기본 씨앗이 씁니다. */
        static constexpr uint64 kGoldenRatio64 = 0x9E3779B97F4A7C15ull;
        /** @brief 2^32 / φ 입니다. 32 비트 씨앗 · 32 비트 결합이 씁니다. */
        static constexpr uint32 kGoldenRatio32 = 0x9E3779B9u;
        /** @brief splitmix64 마무리의 첫 곱수입니다. */
        static constexpr uint64 kSplitMixMultiplier0 = 0xBF58476D1CE4E5B9ull;
        /** @brief splitmix64 마무리의 둘째 곱수입니다. */
        static constexpr uint64 kSplitMixMultiplier1 = 0x94D049BB133111EBull;
        /** @brief FNV-1a 32 비트 기저값입니다. */
        static constexpr uint32 kFNVOffset32 = 2166136261u;
        /** @brief FNV-1a 32 비트 소수입니다. */
        static constexpr uint32 kFNVPrime32 = 16777619u;
        /** @brief FNV-1a 64 비트 기저값입니다. */
        static constexpr uint64 kFNVOffset64 = 14695981039346656037ull;
        /** @brief FNV-1a 64 비트 소수입니다. */
        static constexpr uint64 kFNVPrime64 = 1099511628211ull;
        /** @brief 좌표 해시(`hashCoord`)의 축마다 곱수입니다. 축을 맞바꾸면 다른 값이 나오도록 서로 다른 홀수를 쓴다. */
        static constexpr uint32 kCoordMultiplierX = 0x9e3779b1u;
        static constexpr uint32 kCoordMultiplierY = 0xc2b2ae35u;
        static constexpr uint32 kCoordMultiplierZ = 0x85ebca77u;
        /** @brief 단위 실수(`toUnitFloat`)가 보는 아래 24 비트입니다(float32 가수에 손실 없이 든다). */
        static constexpr uint32 kUnitFloatMask = 0xffffffu;

        /** @brief splitmix64 의 마무리 섞기입니다. 비트를 고르게 퍼뜨립니다. */
        [[nodiscard]] static constexpr uint64 mix64( uint64 value ) noexcept
        {
            value = ( value ^ ( value >> 30 ) ) * kSplitMixMultiplier0;
            value = ( value ^ ( value >> 27 ) ) * kSplitMixMultiplier1;
            return value ^ ( value >> 31 );
        }

        /** @brief 32 비트 섞기(lowbias32, 상태 없는 정수 해시)입니다. 좌표 · 씨앗을 고르게 퍼뜨린다(절차 생성 · 노이즈). */
        [[nodiscard]] static constexpr uint32 mix32( uint32 value ) noexcept
        {
            value = ( value ^ ( value >> 16 ) ) * 0x7feb352du;
            value = ( value ^ ( value >> 15 ) ) * 0x846ca68bu;
            return value ^ ( value >> 16 );
        }

        /**
         * @brief 2 차원 정수 좌표의 해시입니다(`mix32` 섞기). 상태가 없어 어느 셀부터 물어도 같은 값이라 절차 생성(지형 · 나무 · 광석 · 값 노이즈)에 씁니다.
         * @details Core 의 노이즈(`ValueNoise`)도 쓰도록 GameFramework `GameHash` 에서 옮겼다. 언리얼 `FMath::Hash`/`HashCombine` 처럼 Core 해시 도구다.
         */
        [[nodiscard]] static constexpr uint32 hashCoord( int32 x, int32 z, uint32 seed ) noexcept
        {
            return mix32( static_cast<uint32>( x ) * kCoordMultiplierX ^ mix32( static_cast<uint32>( z ) * kCoordMultiplierZ ^ seed ) );
        }

        /** @brief 3 차원 셀의 해시입니다. y 를 섞어 x 에 접은 뒤 2 차원 해시로 넘깁니다. */
        [[nodiscard]] static constexpr uint32 hashCoord( int32 x, int32 y, int32 z, uint32 seed ) noexcept
        {
            return hashCoord( static_cast<int32>( static_cast<uint32>( x ) ^ mix32( static_cast<uint32>( y ) * kCoordMultiplierY ^ seed ) ), z, seed );
        }

        /** @brief 해시의 아래 24 비트를 [0, 1] 실수로 바꿉니다. 확률 비교 · 노이즈 값에 씁니다. */
        [[nodiscard]] static constexpr float32 toUnitFloat( uint32 hash ) noexcept { return static_cast<float32>( hash & kUnitFloatMask ) / static_cast<float32>( kUnitFloatMask ); }
        /** @brief 해시의 아래 24 비트를 [0, 1) 실수로 바꿉니다(1 에 닿지 않는다). 1D 값 노이즈의 격자값 · 정점 위상처럼 한 바퀴를 넘지 않아야 하는 값에 씁니다. */
        [[nodiscard]] static constexpr float32 toUnitFloatExclusive( uint32 hash ) noexcept
        {
            return static_cast<float32>( hash & kUnitFloatMask ) / static_cast<float32>( kUnitFloatMask + 1u );
        }

        /** @brief splitmix64 수열의 다음 값입니다. 상태에 황금비를 더하고 마무리 섞기를 합니다. 고정점이 없어 씨앗 0 도 쓸 수 있습니다. */
        [[nodiscard]] static constexpr uint64 splitMix64Next( uint64& inoutState ) noexcept
        {
            inoutState += kGoldenRatio64;
            return mix64( inoutState );
        }

        /** @brief FNV-1a 32 비트의 한 걸음입니다. @p hash 에 @p value 를 `xor` 한 뒤 소수를 곱합니다. 바이트가 아닌 값(헤더 · 칸 필드)을 하나씩 섞을 때 씁니다. */
        [[nodiscard]] static constexpr uint32 fnvStep32( const uint32 hash, const uint32 value ) noexcept { return ( hash ^ value ) * kFNVPrime32; }
        /** @brief 32 비트 값 @p value 의 네 바이트를 낮은 쪽부터 FNV-1a 32 비트로 섞습니다(와이어 버전 · 패킷 체크섬 머리). 상수식이라 컴파일 때 버전에도 쓴다. */
        [[nodiscard]] static constexpr uint32 fnvStepUint32( uint32 hash, uint32 value ) noexcept
        {
            for ( size_t byteIndex = 0; byteIndex < sizeof( value ); ++byteIndex )
            {
                hash = fnvStep32( hash, value & 0xFFu );
                value >>= 8;
            }
            return hash;
        }

        /** @brief FNV-1a 64 비트의 한 걸음입니다. @p hash 에 @p value 를 `xor` 한 뒤 소수를 곱합니다. */
        [[nodiscard]] static constexpr uint64 fnvStep64( const uint64 hash, const uint64 value ) noexcept { return ( hash ^ value ) * kFNVPrime64; }

        /**
         * @brief FNV-1a 32 비트로 바이트열을 이어 섞습니다. 처음이면 @p hash 에 `kFNVOffset32` 를 넘기고, 이어 섞을 때는 앞 결과를 넘깁니다.
         * @details 바이트를 낮은 주소부터 하나씩 섞습니다. 패킷 체크섬 · 압축 체크섬이 쓰므로 순서와 상수를 바꾸지 않습니다.
         *          실수 · 포인터 칸은 받지 않는다(`appendBytes64` 와 같은 규칙).
         */
        template <typename T>
        [[nodiscard]] static uint32 appendBytes32( uint32 hash, const T* pData, const size_t byteCount ) noexcept
        {
            static_assert( kHasStableBytes<T>, "실수는 appendValue64 로 -0 · NaN 을 맞춰 섞고, 포인터 값은 프로세스마다 달라 바이트로 섞지 않는다" );
            const uint8* pByte = static_cast<const uint8*>( static_cast<const void*>( pData ) );
            for ( size_t index = 0; index < byteCount; ++index )
            {
                hash = fnvStep32( hash, pByte[index] );
            }
            return hash;
        }

        /**
         * @brief FNV-1a 64 비트로 바이트열을 이어 섞습니다. 처음이면 @p hash 에 `kFNVOffset64` 를 넘기고, 이어 섞을 때는 앞 결과를 넘깁니다.
         * @details 바이트를 낮은 주소부터 하나씩 `xor` 한 뒤 소수를 곱합니다. 저장 · 네트워크로 나가는 상태 해시가 쓰므로 순서와 상수를 바꾸지 않습니다.
         *          객체의 바이트가 곧 해시 입력이라 패딩이 있는 구조체에는 쓰지 않습니다.
         *          `float32*` · `float64*` 와 포인터 칸의 주소(`T**`)는 컴파일되지 않는다. 실수 값은 `appendValue64` 가 -0 · NaN 을 맞춰 섞는다.
         *          빈틈: 실수 성분 구조체(float3 같은)의 주소는 형식으로 가려내지 못해 받는다. 결정성 해시에는 성분마다 `appendValue64` 로 넣는다.
         */
        template <typename T>
        [[nodiscard]] static uint64 appendBytes64( uint64 hash, const T* pData, const size_t byteCount ) noexcept
        {
            static_assert( kHasStableBytes<T>, "실수는 appendValue64 로 -0 · NaN 을 맞춰 섞고, 포인터 값은 프로세스마다 달라 바이트로 섞지 않는다" );
            return appendRawBytes64( hash, pData, byteCount );
        }

        /**
         * @brief 값 하나의 바이트를 `appendBytes64` 로 이어 섞습니다. 패딩이 없는 값(정수 · 실수 · 열거형)에만 씁니다.
         * @details 실수는 -0 을 +0 으로, NaN 을 `quiet_NaN()` 한 비트 패턴으로 바꿔 섞는다. 같은 값이 프로세스마다 다른 비트(부호 있는 0 · NaN 페이로드)로 나와
         *          해시만 갈리는 일을 막는다. 상태 해시(`StateHashBuilder`)도 이 함수로 실수를 접어 규칙이 한 곳이다.
         */
        template <typename T>
        [[nodiscard]] static uint64 appendValue64( const uint64 hash, const T& value ) noexcept
        {
            static_assert( std::is_trivially_copyable_v<T>, "바이트로 섞을 수 있는 값만 받는다" );
            if constexpr ( std::is_floating_point_v<T> )
            {
                static_assert( std::is_same_v<T, float32> || std::is_same_v<T, float64>, "float32 · float64 밖의 실수는 정규화 규칙이 없다" );
                T normalized = value == T( 0 ) ? T( 0 ) : value;
                if ( std::isnan( value ) )
                    normalized = std::numeric_limits<T>::quiet_NaN();
                return appendRawBytes64( hash, &normalized, sizeof( T ) );
            }
            else
            {
                static_assert( std::is_pointer_v<T> == false, "포인터 값은 프로세스마다 달라 섞지 않는다" );
                return appendRawBytes64( hash, &value, sizeof( T ) );
            }
        }

        /**
         * @brief 64 비트 FNV-1a 문자열 해시입니다(포인터 + 길이). 쿠킹 산출물 · 저장 · 네트워크의 문자열 키가 쓰므로 값을 바꾸지 않습니다.
         * @details 두 경로 모두 CharT 의 부호 없는 짝 타입을 거친다. 부호 확장을 막기 위해서다. `char` 가 음수면(UTF-8 의 0x80
         *          이상 바이트) 0xFFFFFFFFFFFFFF80 같은 값이 섞여 들어가고, `char` 의 부호 여부는 구현 정의라서 **플랫폼이 바뀌면
         *          해시가 달라진다**(ARM 은 unsigned char 다).
         *          다만 `uint8` 로 고정하면 안 된다. 이 템플릿은 `utf16` 으로도 불리는데(`computeStringHash64( wstring )`), 그러면 넓은
         *          문자가 하위 한 바이트로 잘려 한글처럼 상위 바이트만 다른 문자들이 모두 같은 값으로 해시된다.
         *          @p bIgnoreCase 가 참(기본값)이면 ASCII 대문자를 소문자로 바꿔 섞는다. 대소문자를 구분하려면 거짓을 넘긴다.
         */
        template <typename CharT>
        [[nodiscard]] static constexpr uint64 computeStringHash64( const CharT* pStr, const size_t length, const bool bIgnoreCase = true, const uint64 seed = kFNVOffset64 ) noexcept
        {
            uint64 hash = seed;
            for ( size_t charIndex = 0; charIndex < length; ++charIndex )
            {
                const uint64 c = static_cast<uint64>( static_cast<std::make_unsigned_t<CharT>>( bIgnoreCase ? CharUtil::toLower( pStr[charIndex] ) : pStr[charIndex] ) );
                hash           = fnvStep64( hash, c );
            }
            return hash;
        }

        /** @brief 64 비트 FNV-1a 문자열 해시입니다(string · string_view · fixed_string 등 `data()` · `size()` 를 가진 형식). */
        template <typename StringType, typename = std::enable_if_t<std::is_class_v<StringType>>>
        [[nodiscard]] static constexpr uint64 computeStringHash64( const StringType& str, const bool bIgnoreCase = true, const uint64 seed = kFNVOffset64 ) noexcept
        {
            return computeStringHash64( str.data(), str.size(), bIgnoreCase, seed );
        }

        /** @brief 32 비트 FNV-1a 문자열 해시입니다(포인터 + 길이). 64 비트 쪽과 규칙이 같다(@p bIgnoreCase 경로 포함). 다르면 같은 문자열이 두 경로에서 다르게 해시된다. */
        template <typename CharT>
        [[nodiscard]] static constexpr uint32 computeStringHash32( const CharT* pStr, const size_t length, const bool bIgnoreCase = true, const uint32 seed = kFNVOffset32 ) noexcept
        {
            uint32 hash = seed;
            for ( size_t charIndex = 0; charIndex < length; ++charIndex )
            {
                const uint32 c = static_cast<uint32>( static_cast<std::make_unsigned_t<CharT>>( bIgnoreCase ? CharUtil::toLower( pStr[charIndex] ) : pStr[charIndex] ) );
                hash           = fnvStep32( hash, c );
            }
            return hash;
        }

        /** @brief 32 비트 FNV-1a 문자열 해시입니다(string · string_view · fixed_string 등). */
        template <typename StringType, typename = std::enable_if_t<std::is_class_v<StringType>>>
        [[nodiscard]] static constexpr uint32 computeStringHash32( const StringType& str, const bool bIgnoreCase = true, const uint32 seed = kFNVOffset32 ) noexcept
        {
            return computeStringHash32( str.data(), str.size(), bIgnoreCase, seed );
        }

        /** @brief @p seed 에 @p value 를 섞습니다(boost `hash_combine` 의 64 비트 판). */
        [[nodiscard]] static constexpr uint64 combine( const uint64 seed, const uint64 value ) noexcept
        {
            return seed ^ ( value + kGoldenRatio64 + ( seed << 6 ) + ( seed >> 2 ) );
        }

        /**
         * @brief 여러 값의 해시를 차례로 `combine` 해 하나로 만듭니다. 키 구조체의 `computeHash()` 본문입니다(`return HashUtil::makeHash( _a, _b );`).
         * @details 값마다 `DefaultHash` 를 씁니다(정수 · 열거형 · 문자열 · `computeHash()` 를 가진 키가 섞여도 됩니다). 프로세스 안에서만 쓰는
         *          해시입니다. `std::hash` 는 구현마다 다르므로 파일 · 네트워크로 나가는 해시에는 쓰지 않습니다. 인자가 없으면 컴파일되지 않습니다.
         */
        template <typename TFirst, typename... TRest>
        [[nodiscard]] static uint64 makeHash( const TFirst& first, const TRest&... rest )
        {
            uint64 hash = combine( 0, static_cast<uint64>( DefaultHash<TFirst>{}( first ) ) );
            ( ( hash = combine( hash, static_cast<uint64>( DefaultHash<TRest>{}( rest ) ) ) ), ... );
            return hash;
        }

        /** @brief 임의의 바이너리 버퍼에 대한 IEEE 802.3 CRC32 체크섬입니다(PNG 청크 · 팩 항목 검사). 표는 컴파일 타임에 만든다. */
        static constexpr uint32 computeCRC32( const void* pData, const size_t length ) noexcept
        {
            if ( pData == nullptr || length == 0 )
                return 0;
            const uint8* pBytes = static_cast<const uint8*>( pData );
            uint32       crc    = 0xFFFFFFFFu;
            for ( size_t byteIndex = 0; byteIndex < length; ++byteIndex )
            {
                crc = ( crc >> 8 ) ^ kCRC32Table._arr[( crc ^ pBytes[byteIndex] ) & 0xFFu];
            }
            return ~crc;
        }

    private:
        static constexpr CRC32Table kCRC32Table = CRC32Table::make();

        /** @brief 바이트열로 섞어도 실행마다 같은 칸 형식인지입니다. 실수(-0 · NaN 비트)와 포인터(주소)는 아니다. */
        template <typename T>
        static constexpr bool kHasStableBytes = std::is_floating_point_v<std::remove_cv_t<T>> == false && std::is_pointer_v<std::remove_cv_t<T>> == false;

        /** @brief 형식 검사를 마친 바이트열의 FNV-1a 64 걸음입니다(`appendBytes64` · `appendValue64` 의 몸통). */
        [[nodiscard]] static uint64 appendRawBytes64( uint64 hash, const void* pData, const size_t byteCount ) noexcept
        {
            const uint8* pByte = static_cast<const uint8*>( pData );
            for ( size_t index = 0; index < byteCount; ++index )
            {
                hash = fnvStep64( hash, pByte[index] );
            }
            return hash;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 정수 · 열거형 · 포인터 키의 기본 해시입니다. 황금비 곱셈 한 번 뒤 바이트 순서를 뒤집습니다(피보나치 해싱).
     * @details `std::hash` 는 구현마다 다르다. MSVC 는 바이트마다 FNV-1a 를 돌고(8 바이트 키면 곱셈 여덟 번), libstdc++ · libc++ 는 항등이라
     *          std 구성의 2 의 거듭제곱 버킷(MSVC `unordered_map` 은 아래 비트를 마스크로 자른다)에서 8 바이트 정렬 포인터가 버킷 여덟 개 중 하나에 몰린다.
     *          곱은 위쪽 비트일수록 키의 모든 비트를 섞으므로 바이트를 뒤집어 맨 위 바이트를 맨 아래로 내린다. 위아래 32 비트를 맞바꾸면 아래 비트가 곱의
     *          32 번째 비트 근처라 덜 섞인다(황금비의 아래 32 비트가 약 0.497 · 2^32 여서 8 바이트 간격 포인터 64 개가 버킷 여덟 개 중 두셋에, 연속 정수
     *          65536 개가 버킷 65536 개 중 12 % 에 몰린다). xor 로 접지 않는 까닭은 자체 해시 표가 해시를 다시 `lo ^ hi` 로 접어 태그로 쓰기 때문이다
     *          (`DenseHashTable::makeTag`). xor 로 접어 두면 태그에서 위쪽 절반이 지워져 위 32 비트만 다른 키가 한 태그로 모인다.
     *          값은 프로세스 안에서만 쓴다(해시 컨테이너 · `HashUtil::makeHash`). 파일 · 네트워크로 나가는 해시는 FNV(`appendValue64`)를 쓴다.
     */
    template <typename Key>
    struct DefaultHash<Key, std::enable_if_t<std::is_integral_v<Key> || std::is_enum_v<Key> || std::is_pointer_v<Key>>>
    {
        /** @brief 키를 64 비트로 넓혀 곱하고 바이트 순서를 뒤집어 돌려줍니다. 32 비트 `size_t` 에서는 곱의 위쪽 네 바이트를 뒤집은 값입니다. */
        [[nodiscard]] size_t operator()( const Key key ) const noexcept
        {
            uint64 wide = 0;
            if constexpr ( std::is_pointer_v<Key> )
                wide = static_cast<uint64>( reinterpret_cast<uintptr_t>( key ) );
            else if constexpr ( std::is_enum_v<Key> )
                wide = static_cast<uint64>( static_cast<std::underlying_type_t<Key>>( key ) );
            else
                wide = static_cast<uint64>( key );
            const uint64 product = wide * HashUtil::kGoldenRatio64;
#if defined( __GNUC__ ) || defined( __clang__ )
            return static_cast<size_t>( __builtin_bswap64( product ) );
#else
            return static_cast<size_t>( _byteswap_uint64( product ) ); // <cstdlib>(StdHeaders.h) 가 선언한다
#endif
        }
    };
} // namespace sw
