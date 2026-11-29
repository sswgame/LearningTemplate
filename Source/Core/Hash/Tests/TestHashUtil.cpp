// HashUtil: splitmix64 · boost 결합 · FNV-1a 상수와 알려진 값, makeHash 순서, DefaultHash 의 computeHash · 이종 조회, 넓은 문자 · 비-ASCII 바이트.
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Hash/HashUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    struct HashedKey
    {
        int32 _a;
        int32 _b;

        bool   operator==( const HashedKey& other ) const { return _a == other._a && _b == other._b; }
        uint64 computeHash() const { return sw::HashUtil::makeHash( _a, _b ); }
    };
} // namespace

// splitmix64 · boost 결합 · FNV 는 파일마다 복사돼 있던 식이다. 모은 함수가 옛 식과 같은 값을 내야 네트워크 비교 · 결정적 시뮬레이션이 그대로다.

/**
 * @brief [HashUtilTest] mix64 는 splitmix64 참고 구현(Vigna)의 마무리와 같은 값을 낸다(씨앗 0 의 첫 두 값)
 */
SW_TEST_CASE( HashUtilTest, Mix64MatchesSplitMixReference )
{
    uint64 state = 0;
    state += sw::HashUtil::kGoldenRatio64;
    SW_EXPECT_EQUAL( uint64{ 0xE220A8397B1DCDAFull }, sw::HashUtil::mix64( state ) );
    state += sw::HashUtil::kGoldenRatio64;
    SW_EXPECT_EQUAL( uint64{ 0x6E789E6AA1B965F4ull }, sw::HashUtil::mix64( state ) );
}

/**
 * @brief [HashUtilTest] combine 은 boost hash_combine 의 64 비트 식과 같다
 */
SW_TEST_CASE( HashUtilTest, CombineMatchesBoostFormula )
{
    const uint64 seed  = 0x0123456789ABCDEFull;
    const uint64 value = 42;
    SW_EXPECT_EQUAL( seed ^ ( value + 0x9E3779B97F4A7C15ull + ( seed << 6 ) + ( seed >> 2 ) ), sw::HashUtil::combine( seed, value ) );
}

/**
 * @brief [HashUtilTest] FNV-1a 기저 · 소수는 명세 값이다(64 비트 기저의 끝 자리까지)
 */
SW_TEST_CASE( HashUtilTest, FNVConstantsAreTheSpecValues )
{
    SW_EXPECT_EQUAL( uint32{ 2166136261u }, sw::HashUtil::kFNVOffset32 );
    SW_EXPECT_EQUAL( uint32{ 16777619u }, sw::HashUtil::kFNVPrime32 );
    SW_EXPECT_EQUAL( uint64{ 14695981039346656037ull }, sw::HashUtil::kFNVOffset64 );
    SW_EXPECT_EQUAL( uint64{ 1099511628211ull }, sw::HashUtil::kFNVPrime64 );
}

/**
 * @brief [HashUtilTest] makeHash 는 값마다 DefaultHash 를 차례로 combine 한 값이고, 순서가 바뀌면 값도 바뀐다
 */
SW_TEST_CASE( HashUtilTest, MakeHashCombinesInOrder )
{
    const uint64 first    = static_cast<uint64>( sw::DefaultHash<int32>{}( 3 ) );
    const uint64 second   = static_cast<uint64>( sw::DefaultHash<int32>{}( 4 ) );
    const uint64 expected = sw::HashUtil::combine( sw::HashUtil::combine( 0, first ), second );
    SW_EXPECT_EQUAL( expected, sw::HashUtil::makeHash( int32{ 3 }, int32{ 4 } ) );
    SW_EXPECT_TRUE( sw::HashUtil::makeHash( int32{ 3 }, int32{ 4 } ) != sw::HashUtil::makeHash( int32{ 4 }, int32{ 3 } ) );
}

/**
 * @brief [HashUtilTest] DefaultHash 는 computeHash() 가 있는 키에 그것을, 정수 키에 곱셈 해시를 쓰며 문자열 키의 이종 키 오버로드를 남긴다
 * @details 키 구조체마다 해시 구조체를 두지 않아도 `sw::unordered_map<HashedKey, …>` 가 컴파일되고 찾아야 한다. 문자열 키의 `string_view`
 *          조회(할당 없는 이종 조회)가 기본 해시가 바뀐 뒤에도 같은 해시를 내야 한다.
 */
SW_TEST_CASE( HashUtilTest, DefaultHashUsesComputeHash )
{
    const HashedKey key{ 1, 2 };
    SW_EXPECT_EQUAL( static_cast<size_t>( key.computeHash() ), sw::DefaultHash<HashedKey>{}( key ) );
    // 7 · 황금비의 바이트를 뒤집은 값이다.
    SW_EXPECT_EQUAL( uint64{ 0x538454127B096493ull }, uint64{ 7 } * sw::HashUtil::kGoldenRatio64 );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0x9364097B12548453ull ), sw::DefaultHash<int32>{}( 7 ) );

    const HashedKey                     swapped{ 2, 1 };
    sw::unordered_map<HashedKey, int32> mapValue;
    mapValue[key]     = 10;
    mapValue[swapped] = 20;
    SW_EXPECT_EQUAL( 10, mapValue[key] );
    SW_EXPECT_EQUAL( 20, mapValue[swapped] );

    const sw::string text( "name" );
    SW_EXPECT_EQUAL( sw::DefaultHash<sw::string>{}( text ), sw::DefaultHash<sw::string>{}( sw::string_view( "name" ) ) );
}

/**
 * @brief [HashUtilTest] 정수 · 포인터 기본 해시는 아래 비트가 고르고, 해시 표가 32 비트 태그로 접어도(`lo ^ hi`) 위 32 비트만 다른 키가 갈린다
 * @details 음성 대조: 곱만 돌려주면 8 바이트 정렬 포인터의 아래 세 비트가 모두 0 이라 첫 단언이 진다(std 구성의 MSVC 버킷 마스크가 그 비트를 쓴다).
 *          곱의 위아래 32 비트를 맞바꾸면 아래 세 비트가 덜 섞인 곱의 32~34 번째 비트라 첫 단언이 진다(64 개가 여덟 칸 중 두셋에 몰린다).
 *          곱을 `p ^ ( p >> 32 )` 로 접으면 태그 접기에서 위쪽 절반이 지워져 둘째 단언이 진다.
 */
SW_TEST_CASE( HashUtilTest, IntegerHashSpreadsLowBitsAndKeepsHighHalfInTag )
{
    uint64                               arrStorage[64]{};
    bool                                 arrLowBitsSeen[8]{};
    const sw::DefaultHash<const uint64*> hasher{};
    for ( const uint64& value : arrStorage )
    {
        arrLowBitsSeen[hasher( &value ) & 7u] = true;
    }
    uint32 seenCount = 0;
    for ( const bool bSeen : arrLowBitsSeen )
    {
        seenCount += bSeen ? 1u : 0u;
    }
    SW_EXPECT_TRUE( seenCount >= 6u ); // 64 개를 여덟 칸에 고르게 나누면 칸마다 여덟 개 안팎이다 — 빈 칸 둘까지 둔다

    const auto foldToTag = []( size_t hash )
    {
        const uint64 wide = static_cast<uint64>( hash );
        return static_cast<uint32>( wide ^ ( wide >> 32 ) );
    };
    const sw::DefaultHash<uint64> wideHasher{};
    SW_EXPECT_TRUE( foldToTag( wideHasher( uint64{ 1 } << 32 ) ) != foldToTag( wideHasher( uint64{ 2 } << 32 ) ) );
}

/**
 * @brief [HashUtilTest] 문자열 해시는 FNV-1a 의 알려진 값과 같다(32 · 64 비트, 대소문자 구분)
 * @details 알려진 값은 FNV 명세의 테스트 벡터다. 쿠킹 산출물 · 팩 해시 · 저장 파일의 문자열 키가 이 값으로 디스크에 남으므로 바뀌면 안 된다.
 */
SW_TEST_CASE( HashUtilTest, StringHashMatchesFNVKnownValues )
{
    SW_EXPECT_EQUAL( sw::HashUtil::kFNVOffset64, sw::HashUtil::computeStringHash64( "", 0, false ) );
    SW_EXPECT_EQUAL( sw::HashUtil::kFNVOffset32, sw::HashUtil::computeStringHash32( "", 0, false ) );
    SW_EXPECT_EQUAL( uint64{ 0xAF63DC4C8601EC8Cull }, sw::HashUtil::computeStringHash64( "a", 1, false ) );
    SW_EXPECT_EQUAL( uint64{ 0x85944171F73967E8ull }, sw::HashUtil::computeStringHash64( "foobar", 6, false ) );
    SW_EXPECT_EQUAL( uint32{ 0xE40C292Cu }, sw::HashUtil::computeStringHash32( "a", 1, false ) );
    SW_EXPECT_EQUAL( uint32{ 0xBF9CF968u }, sw::HashUtil::computeStringHash32( "foobar", 6, false ) );
    SW_EXPECT_EQUAL( ( sw::HashUtil::kFNVOffset64 ^ uint64{ 'a' } ) * sw::HashUtil::kFNVPrime64, sw::HashUtil::computeStringHash64( "a", 1, false ) );

    // string_view 오버로드와 이어 섞기(seed)는 포인터 + 길이 판과 같다.
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash64( "foobar", 6, false ), sw::HashUtil::computeStringHash64( std::string_view( "foobar" ), false ) );
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash64( "foobar", 6, false ), sw::HashUtil::computeStringHash64( "bar", 3, false, sw::HashUtil::computeStringHash64( "foo", 3, false ) ) );
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash32( "foobar", 6, false ), sw::HashUtil::computeStringHash32( std::string_view( "foobar" ), false ) );

    // 바이트 이어 섞기는 문자열 해시(대소문자 구분)와 같다.
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash64( "foobar", 6, false ), sw::HashUtil::appendBytes64( sw::HashUtil::kFNVOffset64, "foobar", 6 ) );
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash32( "foobar", 6, false ), sw::HashUtil::appendBytes32( sw::HashUtil::kFNVOffset32, "foobar", 6 ) );
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash64( "a", 1, false ), sw::HashUtil::appendValue64( sw::HashUtil::kFNVOffset64, uint8{ 'a' } ) );

    // 기본값은 대소문자를 무시한다.
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash64( "EngineResourcePath", 18 ), sw::HashUtil::computeStringHash64( "engineresourcepath", 18, false ) );
    SW_EXPECT_TRUE( sw::HashUtil::computeStringHash64( "ABC", 3, false ) != sw::HashUtil::computeStringHash64( "abc", 3, false ) );
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash32( "ABC", 3, true ), sw::HashUtil::computeStringHash32( "abc", 3, true ) );
}

/**
 * @brief [HashUtilTest] 넓은 문자가 하위 한 바이트로 잘리지 않는다
 * @details 부호 확장을 막으려고 `uint8` 로 고정하면 안 된다. 이 해시 템플릿은 `utf16` 으로도 불리는데(`std::hash<fixed_wstring>`), 그러면 넓은 문자가
 *          하위 한 바이트만 남고, 한글처럼 상위 바이트가 의미를 갖는 문자열이 통째로 한 버킷에 뭉친다. 부호 없는 타입은 맞되 폭은 CharT 를 따라야 한다.
 */
SW_TEST_CASE( HashUtilTest, WideCharStringHashIsNotTruncatedToOneByte )
{
    // 상위 바이트만 다르고 하위 바이트는 둘 다 0 이다.
    const utf16 arrWideA[] = { static_cast<utf16>( 0xAC00 ), static_cast<utf16>( 0 ) };
    const utf16 arrWideB[] = { static_cast<utf16>( 0xAD00 ), static_cast<utf16>( 0 ) };

    SW_EXPECT_TRUE( sw::HashUtil::computeStringHash64( arrWideA, 1 ) != sw::HashUtil::computeStringHash64( arrWideB, 1 ) );
    SW_EXPECT_TRUE( sw::HashUtil::computeStringHash32( arrWideA, 1 ) != sw::HashUtil::computeStringHash32( arrWideB, 1 ) );
}

/**
 * @brief [HashUtilTest] 비-ASCII 바이트를 부호 없이 해시한다
 * @details `char` 의 부호성은 구현 정의이고 UTF-8 의 0x80 이상 바이트는 signed char 에서 음수다. 대소문자 무시 경로만 부호 확장되면 같은 바이트가
 *          경로에 따라 다른 값으로 해싱되고, `char` 가 unsigned 인 플랫폼에서는 해시 자체가 달라진다.
 */
SW_TEST_CASE( HashUtilTest, NonASCIIBytesAreHashedAsUnsigned )
{
    // "가" = EA B0 80 은 모든 바이트가 signed char 에서 음수다. 비-ASCII 에는 대소문자가 없으므로 두 해시 경로가 같은 값을 내야 한다.
    const sw::string korean{ "\xEA\xB0\x80" };
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash64( korean.c_str(), korean.size(), false ), sw::HashUtil::computeStringHash64( korean.c_str(), korean.size(), true ) );
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash32( korean.c_str(), korean.size(), false ), sw::HashUtil::computeStringHash32( korean.c_str(), korean.size(), true ) );

    // 바이트 이어 섞기와도 같다(부호 없는 바이트를 섞는다).
    SW_EXPECT_EQUAL( sw::HashUtil::computeStringHash64( korean.c_str(), korean.size(), false ), sw::HashUtil::appendBytes64( sw::HashUtil::kFNVOffset64, korean.c_str(), korean.size() ) );
}
