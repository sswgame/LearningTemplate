/**
 * @file LocalHash.h
 * @brief 프로세스 안에서만 쓰는 해시입니다. 해시 컨테이너의 기본 해시 `DefaultHash` 와, 키 구조체의 여러 칸을 섞는 `LocalHash` 입니다.
 * @details 값이 구현 · 빌드마다 달라도 되는 곳(컨테이너 키 · 프로세스 안 캐시 키)만 쓴다. 파일 · 네트워크 · 쿠킹으로 나가는 값은 `Hash::compute` · `Hasher`(Hash.h)를 쓴다.
 *          언리얼 `GetTypeHash` · `HashCombine`(저장 금지) 자리다.
 *          키 구조체마다 `XxxKeyHash` 구조체를 따로 만들지 않는다. 키에 `computeHash() const` 를 두면 `sw::unordered_map` · `sw::unordered_set`
 *          의 기본 해시(`DefaultHash`)가 그것을 부르고, 여러 칸을 섞는 본문은 `LocalHash::make( _a, _b )` 한 줄이다.
 */
#pragma once
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Hash/RandomMix.h"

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
    /**
     * @brief 정수 · 열거형 · 포인터 키의 기본 해시입니다. 황금비 곱셈 한 번 뒤 바이트 순서를 뒤집습니다(피보나치 해싱).
     * @details `std::hash` 는 구현마다 다르다. MSVC 는 바이트마다 FNV-1a 를 돌고(8 바이트 키면 곱셈 여덟 번), libstdc++ · libc++ 는 항등이라
     *          std 구성의 2 의 거듭제곱 버킷(MSVC `unordered_map` 은 아래 비트를 마스크로 자른다)에서 8 바이트 정렬 포인터가 버킷 여덟 개 중 하나에 몰린다.
     *          곱은 위쪽 비트일수록 키의 모든 비트를 섞으므로 바이트를 뒤집어 맨 위 바이트를 맨 아래로 내린다. 위아래 32 비트를 맞바꾸면 아래 비트가 곱의
     *          32 번째 비트 근처라 덜 섞인다(황금비의 아래 32 비트가 약 0.497 · 2^32 여서 8 바이트 간격 포인터 64 개가 버킷 여덟 개 중 두셋에, 연속 정수
     *          65536 개가 버킷 65536 개 중 12 % 에 몰린다). xor 로 접지 않는 까닭은 자체 해시 표가 해시를 다시 `lo ^ hi` 로 접어 태그로 쓰기 때문이다
     *          (`DenseHashTable::makeTag`). xor 로 접어 두면 태그에서 위쪽 절반이 지워져 위 32 비트만 다른 키가 한 태그로 모인다.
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
            const uint64 product = wide * RandomMix::kGoldenRatio64;
#if defined( __GNUC__ ) || defined( __clang__ )
            return static_cast<size_t>( __builtin_bswap64( product ) );
#else
            return static_cast<size_t>( _byteswap_uint64( product ) ); // <cstdlib>(StdHeaders.h) 가 선언한다
#endif
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @struct LocalHash
     * @brief 프로세스 안 키 해시를 섞는 함수입니다(전부 static). 이름에 Local 이 들어가 저장 · 네트워크 코드에서 쓰면 눈에 띈다.
     */
    struct LocalHash
    {
        /** @brief @p seed 에 @p value 를 섞습니다(boost `hash_combine` 의 64 비트 판). */
        [[nodiscard]] static constexpr uint64 combine( const uint64 seed, const uint64 value ) noexcept
        {
            return seed ^ ( value + RandomMix::kGoldenRatio64 + ( seed << 6 ) + ( seed >> 2 ) );
        }

        /**
         * @brief 여러 값의 해시를 차례로 `combine` 해 하나로 만듭니다. 키 구조체의 `computeHash()` 본문입니다(`return LocalHash::make( _a, _b );`).
         * @details 값마다 `DefaultHash` 를 씁니다(정수 · 열거형 · 문자열 · `computeHash()` 를 가진 키가 섞여도 됩니다). `std::hash` 는 구현마다 다르므로
         *          파일 · 네트워크로 나가는 값에는 쓰지 않습니다. 인자가 없으면 컴파일되지 않습니다.
         */
        template <typename TFirst, typename... TRest>
        [[nodiscard]] static uint64 make( const TFirst& first, const TRest&... rest )
        {
            uint64 hash = combine( 0, static_cast<uint64>( DefaultHash<TFirst>{}( first ) ) );
            ( ( hash = combine( hash, static_cast<uint64>( DefaultHash<TRest>{}( rest ) ) ) ), ... );
            return hash;
        }
    };
} // namespace sw
