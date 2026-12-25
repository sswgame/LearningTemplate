// 해시 입구(Hash::compute · Hasher · Local 알고리즘)와 RandomMix: 알려진 값, 이어 세기, 대소문자 모드, 넓은 문자 · 비-ASCII 바이트, CRC32, DefaultHash.
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHash )

using namespace sw;

namespace
{
    struct HashedKey
    {
        int32 _a;
        int32 _b;

        bool   operator==( const HashedKey& other ) const { return _a == other._a && _b == other._b; }
        uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( _a, _b ); }
    };
} // namespace

// splitmix64 · boost 결합 · FNV 는 파일마다 복사돼 있던 식이다. 모은 함수가 옛 식과 같은 값을 내야 네트워크 비교 · 결정적 시뮬레이션이 그대로다.

/**
 * @brief [RandomMixTest] mix64 는 splitmix64 참고 구현(Vigna)의 마무리와 같은 값을 낸다(씨앗 0 의 첫 두 값)
 */
SW_TEST_CASE( RandomMixTest, Mix64MatchesSplitMixReference )
{
    uint64 state = 0;
    SW_EXPECT_EQUAL( uint64{ 0xE220A8397B1DCDAFull }, RandomMix::splitMix64Next( state ) );
    SW_EXPECT_EQUAL( uint64{ 0x6E789E6AA1B965F4ull }, RandomMix::splitMix64Next( state ) );
    SW_EXPECT_EQUAL( RandomMix::kGoldenRatio64 * 2, state );
}

/**
 * @brief [RandomMixTest] deriveSeed 는 boost hash_combine 의 64 비트 식과 같다(GPU VFX 의 combineUint64 와 같은 값)
 */
SW_TEST_CASE( RandomMixTest, DeriveSeedMatchesBoostFormula )
{
    const uint64 seed  = 0x0123456789ABCDEFull;
    const uint64 value = 42;
    SW_EXPECT_EQUAL( seed ^ ( value + 0x9E3779B97F4A7C15ull + ( seed << 6 ) + ( seed >> 2 ) ), RandomMix::deriveSeed( seed, value ) );
}

/**
 * @brief [RandomMixTest] finalMix32 는 MurmurHash3 fmix32 의 값이다. 값이 바뀌면 노이즈 지형이 달라진다
 * @details 기대값은 MurmurHash3 의 fmix32 식을 따로 계산한 값이다.
 */
SW_TEST_CASE( RandomMixTest, FinalMix32KeepsItsKnownValues )
{
    SW_EXPECT_EQUAL( 0u, RandomMix::finalMix32( 0u ) );
    SW_EXPECT_EQUAL( 0x514E28B7u, RandomMix::finalMix32( 1u ) );
    SW_EXPECT_EQUAL( 0x0DE5C6A9u, RandomMix::finalMix32( 0xDEADBEEFu ) );
    SW_EXPECT_EQUAL( 0x81F16F39u, RandomMix::finalMix32( 0xFFFFFFFFu ) );
}

/**
 * @brief [HashLocalTest] Local 은 값마다 DefaultHash 를 차례로 섞은 값이고(옛 `make` 와 같은 값이라 컨테이너 키의 비용 · 분포가 그대로다), 순서가 바뀌면 값도 바뀐다
 */
SW_TEST_CASE( HashLocalTest, CombinesInOrder )
{
    const uint64 first    = static_cast<uint64>( DefaultHash<int32>{}( 3 ) );
    const uint64 second   = static_cast<uint64>( DefaultHash<int32>{}( 4 ) );
    const uint64 expected = RandomMix::deriveSeed( RandomMix::deriveSeed( 0, first ), second );
    SW_EXPECT_EQUAL( expected, Hash::compute<HashAlgorithm::Local>( int32{ 3 }, int32{ 4 } ) );
    SW_EXPECT_EQUAL( uint64{ 0x48055E9955903CE7ull }, Hash::compute<HashAlgorithm::Local>( int32{ 3 }, int32{ 4 } ) );
    SW_EXPECT_TRUE( Hash::compute<HashAlgorithm::Local>( int32{ 3 }, int32{ 4 } ) != Hash::compute<HashAlgorithm::Local>( int32{ 4 }, int32{ 3 } ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( DefaultHash<int32>{}( 7 ) ), Hash::compute<HashAlgorithm::Local>( int32{ 7 } ) );
}

/**
 * @brief [HashTest] 영속 다이제스트(모드 구성 · 프로토콜 · 임포트 · 쿠킹 키)가 칸을 잇는 빌더 `Hasher` 는 FNV-1a 64 의 알려진 값이다
 * @details 값이 디스크 · 와이어에 남으므로 바뀌면 안 된다. 기대값은 FNV-1a 64 를 따로 계산한 값이다(uint64 42 의 8 바이트, 이어 uint32 7 의 4 바이트).
 *          정수 `add` 는 상수식이라 컴파일 때 버전(`NetWireVersion::combine`)도 같은 값을 낸다.
 */
SW_TEST_CASE( HashTest, PersistentChainMatchesFNVKnownValue )
{
    const uint64 first = Hash::compute( uint64{ 42 } );
    SW_EXPECT_EQUAL( uint64{ 0xFF3ADD6B3789DAEFull }, first );
    SW_EXPECT_EQUAL( first, Hasher{}.add( uint64{ 42 } ).finish() );
    constexpr uint64 kCompileTimeChain = Hasher{}.add( uint64{ 42 } ).add( uint32{ 7 } ).finish();
    static_assert( kCompileTimeChain == 0xE0BFACD7F3DF5D68ull, "정수 add 는 상수식에서 FNV-1a 64 와 같은 값이다" );
    SW_EXPECT_EQUAL( uint64{ 0xE0BFACD7F3DF5D68ull }, Hasher{}.add( uint64{ 42 } ).add( uint32{ 7 } ).finish() );
}

namespace
{
    template <typename Void, typename... TArgs>
    struct CanComputeInternal : std::false_type
    {
    };
    template <typename... TArgs>
    struct CanComputeInternal<std::void_t<decltype( Hash::compute( std::declval<TArgs>()... ) )>, TArgs...> : std::true_type
    {
    };
    /** @brief `Hash::compute( TArgs… )` 가 컴파일되는지입니다. */
    template <typename... TArgs>
    constexpr bool kCanCompute = CanComputeInternal<void, TArgs...>::value;

    // 한 번에 세는 입구만 열려 있고, 앞 결과를 씨앗으로 넘기는 꼴은 컴파일되지 않는다(여러 칸은 Hasher 로만 잇는다).
    static_assert( kCanCompute<uint32> && kCanCompute<uint32, uint64> == false, "정수 해시에 씨앗을 넘길 수 없다" );
    static_assert( kCanCompute<const uint8*, size_t> && kCanCompute<const uint8*, size_t, uint64> == false, "바이트열 해시에 씨앗을 넘길 수 없다" );
    static_assert( kCanCompute<const char*, size_t, TextCase> && kCanCompute<const char*, size_t, TextCase, uint64> == false, "글 해시에 씨앗을 넘길 수 없다" );
    static_assert( kCanCompute<std::string_view, TextCase> && kCanCompute<std::string_view, TextCase, uint64> == false, "글 해시에 씨앗을 넘길 수 없다" );

    struct PaddedKeyInternal
    {
        uint8  _tag;
        uint32 _value;
    };
    // 같은 값이 다른 바이트일 수 있는 형식은 바이트열 FNV 에 넘기지 못한다(칸마다 Hasher::add). CRC32 는 깨짐 검사라 받는다.
    static_assert( kCanCompute<const float32*, size_t> == false && kCanCompute<const float3*, size_t> == false, "실수 · 실수 성분 구조체는 -0 · NaN 비트가 해시를 가른다" );
    static_assert( kCanCompute<const float4*, size_t> == false && kCanCompute<const quaternion*, size_t> == false, "실수 성분 표지(ComponentType)를 둔 형식도 같다" );
    static_assert( kCanCompute<const int2*, size_t>, "정수 성분 벡터는 같은 값이 같은 바이트라 받는다" );
    static_assert( kCanCompute<const PaddedKeyInternal*, size_t> == false, "패딩 바이트가 해시를 가른다" );
    static_assert( kCanCompute<const uint8* const*, size_t> == false, "포인터 값은 프로세스마다 다르다" );
    static_assert( Hash::kHasUniqueBytes<uint32> && Hash::kHasUniqueBytes<HashAlgorithm>, "정수 · 열거는 바이트 그대로 받는다" );

    /** @brief 형식 키가 함수 포인터 템플릿 인자를 가르는지 보는 함수 둘입니다(되돌리기 처리기 열쇠 `UndoStepFunction` 의 꼴). */
    struct TypeKeyFunctionsInternal
    {
        static void first() {}
        static void second() {}
    };
    template <auto TFunction>
    struct KeyedByFunctionInternal
    {
    };
    // 상수식이라 서비스 등록 줄(`SW_ENGINE_SUBSYSTEM`)이 정적 초기화 없이 쓴다.
    static_assert( Hash::computeTypeKey<int32>() != Hash::computeTypeKey<float32>(), "크기가 같은 다른 형식은 키가 다르다" );
} // namespace

/**
 * @brief [HashTest] 칸 경계가 섞이지 않는다. 글을 이어 접으면 {"AB","C"} 와 {"A","BC"} 가 갈린다
 */
SW_TEST_CASE( HashTest, HasherKeepsFieldBoundaries )
{
    const uint64 split  = Hasher{}.add( std::string_view( "AB" ), TextCase::Exact ).add( std::string_view( "C" ), TextCase::Exact ).finish();
    const uint64 moved  = Hasher{}.add( std::string_view( "A" ), TextCase::Exact ).add( std::string_view( "BC" ), TextCase::Exact ).finish();
    const uint64 joined = Hash::compute( std::string_view( "ABC" ), TextCase::Exact );
    SW_EXPECT_NOT_EQUAL( split, moved );
    SW_EXPECT_NOT_EQUAL( split, joined );
}

/**
 * @brief [HashLocalTest] DefaultHash 는 computeHash() 가 있는 키에 그것을, 정수 키에 곱셈 해시를 쓰며 문자열 키의 이종 키 오버로드를 남긴다
 * @details 키 구조체마다 해시 구조체를 두지 않아도 `sw::unordered_map<HashedKey, …>` 가 컴파일되고 찾아야 한다. 문자열 키의 `string_view`
 *          조회(할당 없는 이종 조회)가 기본 해시가 바뀐 뒤에도 같은 해시를 내야 한다.
 */
SW_TEST_CASE( HashLocalTest, DefaultHashUsesComputeHash )
{
    const HashedKey key{ 1, 2 };
    SW_EXPECT_EQUAL( static_cast<size_t>( key.computeHash() ), DefaultHash<HashedKey>{}( key ) );
    // 7 · 황금비의 바이트를 뒤집은 값이다.
    SW_EXPECT_EQUAL( uint64{ 0x538454127B096493ull }, uint64{ 7 } * RandomMix::kGoldenRatio64 );
    SW_EXPECT_EQUAL( static_cast<size_t>( 0x9364097B12548453ull ), DefaultHash<int32>{}( 7 ) );

    const HashedKey                 swapped{ 2, 1 };
    unordered_map<HashedKey, int32> mapValue;
    mapValue[key]     = 10;
    mapValue[swapped] = 20;
    SW_EXPECT_EQUAL( 10, mapValue[key] );
    SW_EXPECT_EQUAL( 20, mapValue[swapped] );

    const string text( "name" );
    SW_EXPECT_EQUAL( DefaultHash<string>{}( text ), DefaultHash<string>{}( string_view( "name" ) ) );
}

/**
 * @brief [HashLocalTest] 정수 · 포인터 기본 해시는 아래 비트가 고르고, 해시 표가 32 비트 태그로 접어도(`lo ^ hi`) 위 32 비트만 다른 키가 갈린다
 * @details 음성 대조: 곱만 돌려주면 8 바이트 정렬 포인터의 아래 세 비트가 모두 0 이라 첫 단언이 진다(std 구성의 MSVC 버킷 마스크가 그 비트를 쓴다).
 *          곱의 위아래 32 비트를 맞바꾸면 아래 세 비트가 덜 섞인 곱의 32~34 번째 비트라 첫 단언이 진다(64 개가 여덟 칸 중 두셋에 몰린다).
 *          곱을 `p ^ ( p >> 32 )` 로 접으면 태그 접기에서 위쪽 절반이 지워져 둘째 단언이 진다.
 */
SW_TEST_CASE( HashLocalTest, IntegerHashSpreadsLowBitsAndKeepsHighHalfInTag )
{
    uint64                           arrStorage[64]{};
    bool                             arrLowBitsSeen[8]{};
    const DefaultHash<const uint64*> hasher{};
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
    const DefaultHash<uint64> wideHasher{};
    SW_EXPECT_TRUE( foldToTag( wideHasher( uint64{ 1 } << 32 ) ) != foldToTag( wideHasher( uint64{ 2 } << 32 ) ) );
}

/**
 * @brief [HashTest] 글 해시는 FNV-1a 의 알려진 값과 같다(32 · 64 비트, 철자 그대로)
 * @details 알려진 값은 FNV 명세의 테스트 벡터다. 쿠킹 산출물 · 팩 해시 · 저장 파일의 문자열 키가 이 값으로 디스크에 남으므로 바뀌면 안 된다.
 */
SW_TEST_CASE( HashTest, TextMatchesFNVKnownValues )
{
    SW_EXPECT_EQUAL( uint64{ 14695981039346656037ull }, Hash::kSeed64 );
    SW_EXPECT_EQUAL( uint32{ 2166136261u }, Hash::kSeed32 );
    SW_EXPECT_EQUAL( Hash::kSeed64, Hash::compute( "", 0, TextCase::Exact ) );
    SW_EXPECT_EQUAL( Hash::kSeed32, Hash::compute<HashAlgorithm::FNV1a32>( "", 0, TextCase::Exact ) );
    SW_EXPECT_EQUAL( uint64{ 0xAF63DC4C8601EC8Cull }, Hash::compute( "a", 1, TextCase::Exact ) );
    SW_EXPECT_EQUAL( uint64{ 0x85944171F73967E8ull }, Hash::compute( "foobar", 6, TextCase::Exact ) );
    SW_EXPECT_EQUAL( uint32{ 0xE40C292Cu }, Hash::compute<HashAlgorithm::FNV1a32>( "a", 1, TextCase::Exact ) );
    SW_EXPECT_EQUAL( uint32{ 0xBF9CF968u }, Hash::compute<HashAlgorithm::FNV1a32>( "foobar", 6, TextCase::Exact ) );
    SW_EXPECT_EQUAL( ( Hash::kSeed64 ^ uint64{ 'a' } ) * uint64{ 1099511628211ull }, Hash::compute( "a", 1, TextCase::Exact ) );
    SW_EXPECT_EQUAL( ( Hash::kSeed32 ^ uint32{ 'a' } ) * uint32{ 16777619u }, Hash::compute<HashAlgorithm::FNV1a32>( "a", 1, TextCase::Exact ) );

    // string_view 오버로드는 포인터 + 길이 판과 같다.
    SW_EXPECT_EQUAL( Hash::compute( "foobar", 6, TextCase::Exact ), Hash::compute( std::string_view( "foobar" ), TextCase::Exact ) );
    SW_EXPECT_EQUAL( Hash::compute<HashAlgorithm::FNV1a32>( "foobar", 6, TextCase::Exact ), Hash::compute<HashAlgorithm::FNV1a32>( std::string_view( "foobar" ), TextCase::Exact ) );

    // 대소문자 무시는 ASCII 소문자로 맞춘 철자와 같다.
    SW_EXPECT_EQUAL( Hash::compute( "EngineResourcePath", 18, TextCase::IgnoreCase ), Hash::compute( "engineresourcepath", 18, TextCase::Exact ) );
    SW_EXPECT_TRUE( Hash::compute( "ABC", 3, TextCase::Exact ) != Hash::compute( "abc", 3, TextCase::Exact ) );
    SW_EXPECT_EQUAL( Hash::compute<HashAlgorithm::FNV1a32>( "ABC", 3, TextCase::IgnoreCase ), Hash::compute<HashAlgorithm::FNV1a32>( "abc", 3, TextCase::IgnoreCase ) );
}

/**
 * @brief [HashTest] 바이트 · 값 · 글의 세 입구가 같은 바이트에서 같은 값을 낸다(옛 appendBytes64 · appendValue64 · fnvStepUint32 · ContentHash 와 같은 FNV 걸음)
 * @details 값 해시는 낮은 바이트부터 섞어 와이어 버전(`NetWireVersion::combine`)의 옛 값과 같다.
 */
SW_TEST_CASE( HashTest, BytesValueAndTextAgree )
{
    SW_EXPECT_EQUAL( Hash::compute( "foobar", 6, TextCase::Exact ), Hash::compute( "foobar", 6 ) );
    SW_EXPECT_EQUAL( Hash::compute<HashAlgorithm::FNV1a32>( "foobar", 6, TextCase::Exact ), Hash::compute<HashAlgorithm::FNV1a32>( "foobar", 6 ) );
    SW_EXPECT_EQUAL( Hash::compute( "a", 1, TextCase::Exact ), Hash::compute( uint8{ 'a' } ) );

    const uint32     word                = 0x04030201u;
    const uint8      arrLittleEndian[4]  = { 0x01, 0x02, 0x03, 0x04 };
    const uint32     expectedFromBytes32 = Hash::compute<HashAlgorithm::FNV1a32>( arrLittleEndian, sizeof( arrLittleEndian ) );
    constexpr uint32 kCompileTimeWord    = Hash::compute<HashAlgorithm::FNV1a32>( 0x04030201u );
    SW_EXPECT_EQUAL( expectedFromBytes32, Hash::compute<HashAlgorithm::FNV1a32>( word ) );
    SW_EXPECT_EQUAL( expectedFromBytes32, kCompileTimeWord );
    SW_EXPECT_EQUAL( Hash::compute( arrLittleEndian, sizeof( arrLittleEndian ) ), Hash::compute( word ) );
}

/**
 * @brief [HashTest] 빌더는 길이를 앞에 두고 같은 걸음을 잇는다. 실수의 -0 · NaN 을 맞추고, 보통 실수는 바이트 그대로다
 */
SW_TEST_CASE( HashTest, HasherMatchesOneShotChain )
{
    Hasher text;
    text.add( std::string_view( "Hero" ), TextCase::IgnoreCase );
    SW_EXPECT_EQUAL( Hasher{}.add( uint32{ 4 } ).add( reinterpret_cast<const uint8*>( "hero" ), 4 ).finish(), text.finish() );

    Hasher bytes;
    bytes.add( reinterpret_cast<const uint8*>( "abc" ), 3 );
    SW_EXPECT_EQUAL( Hash::compute( "abc", 3 ), bytes.finish() );

    Hasher continued( Hash::compute( "ab", 2, TextCase::Exact ) );
    continued.add( reinterpret_cast<const uint8*>( "c" ), 1 );
    SW_EXPECT_EQUAL( Hash::compute( "abc", 3 ), continued.finish() );

    Hasher positiveZero;
    positiveZero.add( 0.0 );
    Hasher negativeZero;
    negativeZero.add( -0.0 );
    SW_EXPECT_EQUAL( positiveZero.finish(), negativeZero.finish() );

    const float32 plain = 1.5f;
    Hasher        plainHasher;
    plainHasher.add( plain );
    SW_EXPECT_EQUAL( Hash::compute( reinterpret_cast<const uint8*>( &plain ), sizeof( plain ) ), plainHasher.finish() );

    // 벡터 · 쿼터니언도 성분마다 맞춘다(-0 성분과 +0 성분이 같은 해시). 성분 해시는 `_x` 부터 값 add 를 이은 값이다.
    SW_EXPECT_EQUAL( Hasher{}.add( float3{ 0.0f, 1.0f, 0.0f } ).finish(), Hasher{}.add( float3{ -0.0f, 1.0f, -0.0f } ).finish() );
    SW_EXPECT_EQUAL( Hasher{}.add( quaternion{ 0.0f, 0.0f, 0.0f, 1.0f } ).finish(), Hasher{}.add( quaternion{ -0.0f, 0.0f, -0.0f, 1.0f } ).finish() );
    SW_EXPECT_EQUAL( Hasher{}.add( float4{ 1.0f, 2.0f, 3.0f, 4.0f } ).finish(), Hasher{}.add( 1.0f ).add( 2.0f ).add( 3.0f ).add( 4.0f ).finish() );
}

/**
 * @brief [HashTest] 넓은 문자가 하위 한 바이트로 잘리지 않는다
 * @details 부호 확장을 막으려고 `uint8` 로 고정하면 안 된다. 이 템플릿은 `utf16` 으로도 불리는데(`std::hash<fixed_wstring>`), 그러면 넓은 문자가
 *          하위 한 바이트만 남고, 한글처럼 상위 바이트가 의미를 갖는 문자열이 통째로 한 버킷에 뭉친다. 부호 없는 타입은 맞되 폭은 CharT 를 따라야 한다.
 */
SW_TEST_CASE( HashTest, WideCharTextIsNotTruncatedToOneByte )
{
    // 상위 바이트만 다르고 하위 바이트는 둘 다 0 이다.
    const utf16 arrWideA[] = { static_cast<utf16>( 0xAC00 ), static_cast<utf16>( 0 ) };
    const utf16 arrWideB[] = { static_cast<utf16>( 0xAD00 ), static_cast<utf16>( 0 ) };

    SW_EXPECT_TRUE( Hash::compute( arrWideA, 1, TextCase::IgnoreCase ) != Hash::compute( arrWideB, 1, TextCase::IgnoreCase ) );
    SW_EXPECT_TRUE( Hash::compute<HashAlgorithm::FNV1a32>( arrWideA, 1, TextCase::IgnoreCase ) != Hash::compute<HashAlgorithm::FNV1a32>( arrWideB, 1, TextCase::IgnoreCase ) );
}

/**
 * @brief [HashTest] 비-ASCII 바이트를 부호 없이 해시한다
 * @details `char` 의 부호성은 구현 정의이고 UTF-8 의 0x80 이상 바이트는 signed char 에서 음수다. 대소문자 무시 경로만 부호 확장되면 같은 바이트가
 *          경로에 따라 다른 값으로 해시되고, `char` 가 unsigned 인 플랫폼에서는 해시 자체가 달라진다.
 */
SW_TEST_CASE( HashTest, NonASCIIBytesAreHashedAsUnsigned )
{
    // "가" = EA B0 80 은 모든 바이트가 signed char 에서 음수다. 비-ASCII 에는 대소문자가 없으므로 두 모드가 같은 값을 내야 한다.
    const string korean{ "\xEA\xB0\x80" };
    SW_EXPECT_EQUAL( Hash::compute( korean.c_str(), korean.size(), TextCase::Exact ), Hash::compute( korean.c_str(), korean.size(), TextCase::IgnoreCase ) );
    SW_EXPECT_EQUAL( Hash::compute<HashAlgorithm::FNV1a32>( korean.c_str(), korean.size(), TextCase::Exact ), Hash::compute<HashAlgorithm::FNV1a32>( korean.c_str(), korean.size(), TextCase::IgnoreCase ) );
    SW_EXPECT_EQUAL( Hash::compute( korean.c_str(), korean.size(), TextCase::Exact ), Hash::compute( korean.c_str(), korean.size() ) );
}

/**
 * @brief [HashTest] CRC32 는 IEEE 802.3 의 알려진 값과 같다(PNG · 팩 블록 형식이 이 값을 요구한다)
 */
SW_TEST_CASE( HashTest, CRC32MatchesKnownValue )
{
    SW_EXPECT_EQUAL( uint32{ 0xCBF43926u }, Hash::compute<HashAlgorithm::CRC32>( "123456789", 9 ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, Hash::compute<HashAlgorithm::CRC32>( static_cast<const uint8*>( nullptr ), 0 ) );
}

/**
 * @brief [HashTest] 해시 글은 16 자리 소문자로 쓰고 같은 값으로 돌아온다. 대문자는 받고, 자리 수가 16 이 아니거나 16 진이 아닌 글은 거절하며 값을 건드리지 않는다
 */
SW_TEST_CASE( HashTest, TextRoundTripsAndRejectsWrongLength )
{
    const uint64 value = 0x0123456789abcdefull;
    const string text  = HexUtil::encodeUint64( value );
    SW_EXPECT_EQUAL( string( "0123456789abcdef" ), text );
    uint64 parsed = 0;
    SW_REQUIRE_TRUE( Hash::tryParseText( text, parsed ) );
    SW_EXPECT_EQUAL( value, parsed );
    SW_EXPECT_EQUAL( string( "000000000000002a" ), HexUtil::encodeUint64( 42 ) );
    SW_REQUIRE_TRUE( Hash::tryParseText( "0123456789ABCDEF", parsed ) );
    SW_EXPECT_EQUAL( value, parsed );

    uint64 untouched = 7;
    SW_EXPECT_FALSE( Hash::tryParseText( "2a", untouched ) );
    SW_EXPECT_FALSE( Hash::tryParseText( "0123456789abcdef0", untouched ) );
    SW_EXPECT_FALSE( Hash::tryParseText( "", untouched ) );
    SW_EXPECT_FALSE( Hash::tryParseText( "0123456789abcdeg", untouched ) );
    SW_EXPECT_EQUAL( uint64{ 7 }, untouched );
}

/**
 * @brief [HashTest] 글 목록 해시는 글의 경계를 센다 — 이어 붙이면 같은 바이트인 {"AB","C"} 와 {"A","BC"}, 빈 글이 하나 더 있는 목록이 다른 값이다
 */
SW_TEST_CASE( HashTest, TextListHashKeepsBoundaries )
{
    const auto hashList = []( const vector<string>& listText )
    {
        Hasher hasher;
        hasher.addEach( listText, TextCase::Exact );
        return hasher.finish();
    };
    SW_EXPECT_NOT_EQUAL( hashList( { "AB", "C" } ), hashList( { "A", "BC" } ) );
    SW_EXPECT_NOT_EQUAL( hashList( { "A" } ), hashList( { "A", "" } ) );
    SW_EXPECT_EQUAL( hashList( { "A", "BC" } ), hashList( { "A", "BC" } ) );
}

/**
 * @brief [HashTest] 형식 키는 형식마다 다르고 같은 형식이면 같다. `T` 와 `const T` 를 가르고, 함수 포인터 템플릿 인자도 가른다
 * @details 서비스 조회는 const 칸을 따로 찾고(`SubsystemCollection::registerBorrowed`), 되돌리기 처리기는 함수마다 열쇠가 달라야 한다.
 */
SW_TEST_CASE( HashTest, TypeKeySeparatesTypesConstAndFunctionArguments )
{
    SW_EXPECT_EQUAL( Hash::computeTypeKey<HashedKey>(), Hash::computeTypeKey<HashedKey>() );
    SW_EXPECT_NOT_EQUAL( Hash::computeTypeKey<int32>(), Hash::computeTypeKey<uint32>() );
    SW_EXPECT_NOT_EQUAL( Hash::computeTypeKey<HashedKey>(), Hash::computeTypeKey<const HashedKey>() );
    SW_EXPECT_NOT_EQUAL( Hash::computeTypeKey<KeyedByFunctionInternal<&TypeKeyFunctionsInternal::first>>(),
                         Hash::computeTypeKey<KeyedByFunctionInternal<&TypeKeyFunctionsInternal::second>>() );
}

SW_TEST_FILE_END()
