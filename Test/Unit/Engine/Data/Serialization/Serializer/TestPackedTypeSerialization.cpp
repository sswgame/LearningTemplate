// 압축 타입(half · unorm/snorm · OctahedralNormal · RGB10A2)의 직렬화와 인자 변환 — 이진 비트 왕복, 글 왕복, 틀린 글 거절, 숫자 목록 칸 수, 인자 변환의 범위 ·
// 유한 검사, 내장 타입 표의 갈래 · 숫자 읽기 · 쓰기(nogpu). UI 바인딩의 갈래는 `UIBindingValueTypeTest` 가 본다.
#include "pch.h"

#include "Core/Math/Color.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskArgs.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/EulerAnglesTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestPackedTypeSerialization )

using namespace sw;

namespace
{
    /** @brief 압축 타입 직렬화 테스트의 도우미입니다. */
    struct PackedTypeSerializationTestInternal
    {
        /** @brief 두 값의 바이트가 같은지입니다(압축 타입은 비트 복사 가능하고 패딩이 없다). */
        template <typename T>
        static bool hasSameBits( const T& left, const T& right )
        {
            return Memory::compare( &left, &right, sizeof( T ) ) == 0;
        }

        /** @brief 이진 처리기로 쓰고 읽어 같은 비트인지 봅니다. 크기는 `sizeof( T )` 이어야 한다. */
        template <typename T>
        static void expectBinaryRoundTrip( const SerializeContext& context, const utf8* pTypeName, const T& value )
        {
            const SerializeContext::BinaryWriteFunction* pWriter = context.findBinaryWriter( hashed_string( pTypeName ) );
            const SerializeContext::BinaryReadFunction*  pReader = context.findBinaryReader( hashed_string( pTypeName ) );
            SW_EXPECT_NOT_NULL( pWriter );
            SW_EXPECT_NOT_NULL( pReader );
            if ( pWriter == nullptr || pReader == nullptr )
                return;
            vector<uint8> bytes;
            ( *pWriter )( &value, bytes );
            SW_EXPECT_EQUAL( sizeof( T ), bytes.size() );
            T      readBack{};
            size_t offset{ 0 };
            SW_EXPECT_TRUE_MSG( ( *pReader )( &readBack, bytes.data(), bytes.size(), offset ), pTypeName );
            SW_EXPECT_EQUAL( bytes.size(), offset );
            SW_EXPECT_TRUE_MSG( hasSameBits( value, readBack ), pTypeName );
        }

        /** @brief 글 처리기로 쓰고 읽어 같은 비트인지 봅니다. @p outText 에 쓴 글을 돌려줍니다. */
        template <typename T>
        static void expectTextRoundTrip( const SerializeContext& context, const utf8* pTypeName, const T& value, string& outText )
        {
            const SerializeContext::TextWriteFunction* pWriter = context.findTextWriter( hashed_string( pTypeName ) );
            const SerializeContext::TextReadFunction*  pReader = context.findTextReader( hashed_string( pTypeName ) );
            SW_EXPECT_NOT_NULL( pWriter );
            SW_EXPECT_NOT_NULL( pReader );
            if ( pWriter == nullptr || pReader == nullptr )
                return;
            outText = ( *pWriter )( &value );
            T readBack{};
            SW_EXPECT_TRUE_MSG( ( *pReader )( &readBack, outText ), outText.c_str() );
            SW_EXPECT_TRUE_MSG( hasSameBits( value, readBack ), outText.c_str() );
        }

        template <typename T>
        static void expectTextRoundTrip( const SerializeContext& context, const utf8* pTypeName, const T& value )
        {
            string text;
            expectTextRoundTrip( context, pTypeName, value, text );
        }

        /** @brief 글 읽기가 거절되고 값이 그대로인지 봅니다. */
        template <typename T>
        static void expectTextRejected( const SerializeContext& context, const utf8* pTypeName, const T& original, const utf8* pText )
        {
            const SerializeContext::TextReadFunction* pReader = context.findTextReader( hashed_string( pTypeName ) );
            SW_EXPECT_NOT_NULL( pReader );
            if ( pReader == nullptr )
                return;
            T value = original;
            SW_EXPECT_FALSE_MSG( ( *pReader )( &value, pText ), pText );
            SW_EXPECT_TRUE_MSG( hasSameBits( value, original ), pText );
        }
    };
} // namespace

/**
 * @brief [PackedValueSerializationTest] 표의 모든 내장 타입은 이진 · 글 처리기를 둘 다 가진다
 * @details `ReflectBuiltins.xxx` 의 줄(`TextConv` 가 `none` 인 줄은 손으로 등록한다)마다 처리기가 있어야 한다. 줄만 더하고 글 처리기를 빠뜨리면 그 타입의
 *          프로퍼티가 저장 단계에서야 "읽지 못함" 으로 드러난다.
 */
SW_TEST_CASE( PackedValueSerializationTest, EveryBuiltinTypeHasBinaryAndTextHandler )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    uint32                 rowCount{ 0 };
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, ... ) \
    {                                                                \
        const hashed_string typeName( #CanonicalName );                      \
        SW_EXPECT_NOT_NULL( context.findBinaryWriter( typeName ) );  \
        SW_EXPECT_NOT_NULL( context.findBinaryReader( typeName ) );  \
        SW_EXPECT_NOT_NULL( context.findTextWriter( typeName ) );    \
        SW_EXPECT_NOT_NULL( context.findTextReader( typeName ) );    \
        ++rowCount;                                                  \
    }
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
    SW_EXPECT_EQUAL( static_cast<uint32>( ReflectBuiltinIndex::kCount ), rowCount );
}

/**
 * @brief [PackedValueSerializationTest] 이진 처리기는 압축 타입의 비트를 그대로 옮긴다 — NaN 페이로드와 snorm 의 정수 최솟값도
 */
SW_TEST_CASE( PackedValueSerializationTest, BinaryRoundTripKeepsEveryBit )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    using Test                     = PackedTypeSerializationTestInternal;

    Test::expectBinaryRoundTrip( context, "half", half::fromBits( 0x7C01u ) ); // 신호 NaN 페이로드는 글로는 못 가지만 이진은 비트 그대로다
    Test::expectBinaryRoundTrip( context, "half", half::fromBits( 0xFC00u ) );
    Test::expectBinaryRoundTrip( context, "half2", half2{ half::fromBits( 0x3C00u ), half::fromBits( 0xBC01u ) } );
    Test::expectBinaryRoundTrip( context, "half3", half3{ half::fromBits( 1u ), half::fromBits( 2u ), half::fromBits( 3u ) } );
    Test::expectBinaryRoundTrip( context, "half4", half4{ half::fromBits( 1u ), half::fromBits( 2u ), half::fromBits( 3u ), half::fromBits( 0x7FFFu ) } );
    Test::expectBinaryRoundTrip( context, "unorm8", unorm8::fromRaw( 200 ) );
    Test::expectBinaryRoundTrip( context, "unorm16", unorm16::fromRaw( 54321 ) );
    Test::expectBinaryRoundTrip( context, "snorm8", snorm8::fromRaw( -128 ) );
    Test::expectBinaryRoundTrip( context, "snorm16", snorm16::fromRaw( -32768 ) );
    unorm8x4 color{};
    color._arrValue[0] = unorm8::fromRaw( 1 );
    color._arrValue[3] = unorm8::fromRaw( 255 );
    Test::expectBinaryRoundTrip( context, "unorm8x4", color );
    snorm16x4 vector4{};
    vector4._arrValue[1] = snorm16::fromRaw( -32768 );
    vector4._arrValue[2] = snorm16::fromRaw( 32767 );
    Test::expectBinaryRoundTrip( context, "snorm16x4", vector4 );
    Test::expectBinaryRoundTrip( context, "OctahedralNormal", OctahedralNormal{ snorm16::fromRaw( -32768 ), snorm16::fromRaw( 7 ) } );
    Test::expectBinaryRoundTrip( context, "RGB10A2", RGB10A2::fromPacked( 0xDEADBEEFu ) );
}

/**
 * @brief [PackedValueSerializationTest] 글 처리기는 유한한 half 65536 개 가운데 NaN · 무한대를 뺀 모든 비트 패턴을 같은 비트로 되돌린다
 */
SW_TEST_CASE( PackedValueSerializationTest, TextRoundTripKeepsEveryFiniteHalf )
{
    const SerializeContext               context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    const SerializeContext::TextWriteFunction* pWriter = context.findTextWriter( hashed_string( "half" ) );
    const SerializeContext::TextReadFunction*  pReader = context.findTextReader( hashed_string( "half" ) );
    SW_REQUIRE_NOT_NULL( pWriter );
    SW_REQUIRE_NOT_NULL( pReader );

    uint32 mismatchCount{ 0 };
    for ( uint32 bits = 0; bits <= 0xFFFFu; ++bits )
    {
        const half value = half::fromBits( static_cast<uint16>( bits ) );
        if ( value.isFinite() == false )
            continue;
        const string text = ( *pWriter )( &value );
        half         readBack{};
        const bool   bRead = ( *pReader )( &readBack, text );
        if ( bRead == false || readBack.getBits() != value.getBits() )
            ++mismatchCount;
    }
    SW_EXPECT_EQUAL( uint32{ 0 }, mismatchCount );

    // 무한대 글은 실수 읽기가 유한한 값만 받아 거절된다 - 값은 그대로다(이진은 비트 그대로, 위 테스트).
    PackedTypeSerializationTestInternal::expectTextRejected( context, "half", half::fromFloat( 2.0f ), "inf" );
}

/**
 * @brief [PackedValueSerializationTest] 정규화 정수와 묶음, 옥타헤드럴 좌표, RGB10A2 는 글 왕복에서 비트가 같다
 * @details snorm 의 정수 최솟값(-128 · -32768)은 풀면 -1 이라 글로는 -최대 로 간다(`fromFloat` 가 최솟값을 만들지 않는다) — 여기서는 -최대 이상만 본다.
 */
SW_TEST_CASE( PackedValueSerializationTest, TextRoundTripKeepsNormalizedAndPackedBits )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    using Test                     = PackedTypeSerializationTestInternal;

    for ( uint32 raw = 0; raw <= 255; ++raw )
    {
        Test::expectTextRoundTrip( context, "unorm8", unorm8::fromRaw( static_cast<uint8>( raw ) ) );
    }
    for ( int32 raw = -127; raw <= 127; ++raw )
    {
        Test::expectTextRoundTrip( context, "snorm8", snorm8::fromRaw( static_cast<int8>( raw ) ) );
    }
    for ( const uint16 raw : { uint16{ 0 }, uint16{ 1 }, uint16{ 255 }, uint16{ 12345 }, uint16{ 40000 }, uint16{ 65534 }, uint16{ 65535 } } )
    {
        Test::expectTextRoundTrip( context, "unorm16", unorm16::fromRaw( raw ) );
    }
    for ( const int16 raw : { int16{ -32767 }, int16{ -12345 }, int16{ -1 }, int16{ 0 }, int16{ 1 }, int16{ 32766 }, int16{ 32767 } } )
    {
        Test::expectTextRoundTrip( context, "snorm16", snorm16::fromRaw( raw ) );
    }

    // 묶음과 그 밖의 타입은 결정적 난수 비트로 본다. 정수 최솟값은 글로 -최대 가 되므로 뺀다.
    DeterministicRandom32 random{ 0x2468ACE1u };
    for ( uint32 sampleIndex = 0; sampleIndex < 500; ++sampleIndex )
    {
        unorm8x4 color{};
        for ( unorm8& channel : color._arrValue )
        {
            channel = unorm8::fromRaw( static_cast<uint8>( random.nextUint() % 256u ) );
        }
        Test::expectTextRoundTrip( context, "unorm8x4", color );

        snorm8x4 signedColor{};
        for ( snorm8& channel : signedColor._arrValue )
        {
            channel = snorm8::fromRaw( static_cast<int8>( static_cast<int32>( random.nextUint() % 255u ) - 127 ) );
        }
        Test::expectTextRoundTrip( context, "snorm8x4", signedColor );

        snorm16x4 vector4{};
        for ( snorm16& component : vector4._arrValue )
        {
            component = snorm16::fromRaw( static_cast<int16>( static_cast<int32>( random.nextUint() % 65535u ) - 32767 ) );
        }
        Test::expectTextRoundTrip( context, "snorm16x4", vector4 );

        const float32 directionX = static_cast<float32>( random.nextUint() % 2001u ) - 1000.0f;
        const float32 directionY = static_cast<float32>( random.nextUint() % 2001u ) - 1000.0f;
        const float32 directionZ = static_cast<float32>( random.nextUint() % 2001u ) - 1000.0f;
        Test::expectTextRoundTrip( context, "OctahedralNormal", OctahedralNormal::fromNormal( float3{ directionX, directionY, directionZ } ) );
        Test::expectTextRoundTrip( context, "RGB10A2", RGB10A2::fromPacked( random.nextUint() ) );
        const float32 scaled = static_cast<float32>( random.nextUint() % 2001u ) * 0.37f - 300.0f;
        Test::expectTextRoundTrip( context, "half4", half4::fromFloat4( float4{ scaled, 0.1f, -0.0f, 65504.0f } ) );
    }

    // 쓴 글은 성분 실수의 쉼표 목록이다.
    string text;
    Test::expectTextRoundTrip( context, "half3", half3::fromFloat3( float3{ 0.5f, 1.0f, 0.25f } ), text );
    SW_EXPECT_EQUAL( string( "0.5,1,0.25" ), text );
    Test::expectTextRoundTrip( context, "unorm16x2", unorm16x2::fromFloat2( float2{ 0.0f, 1.0f } ), text );
    SW_EXPECT_EQUAL( string( "0,1" ), text );
}

/**
 * @brief [PackedValueSerializationTest] 글 읽기는 개수가 틀리거나 범위를 넘거나 숫자가 아니면 거절하고 값을 그대로 둔다
 * @details `unorm8` 에 "5" 가 말없이 1 로 잘리지 않아야 한다(정수 필드가 범위를 넘는 글을 거절하는 것과 같은 규칙).
 */
SW_TEST_CASE( PackedValueSerializationTest, TextReadRejectsWrongCountOutOfRangeAndNonNumbers )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    using Test                     = PackedTypeSerializationTestInternal;

    SW_EXPECT_LOG( "Serialization.PackedValueOutOfRange" ); // 범위를 넘는 성분은 이유를 남긴다(개수 · 숫자가 틀린 글은 말없이 거절한다)
    {
        Test::expectTextRejected( context, "unorm8", unorm8::fromRaw( 9 ), "5" );
        Test::expectTextRejected( context, "unorm8", unorm8::fromRaw( 9 ), "-0.5" );
        Test::expectTextRejected( context, "snorm16", snorm16::fromRaw( 9 ), "1.5" );
        Test::expectTextRejected( context, "half", half::fromFloat( 1.0f ), "70000" );
        Test::expectTextRejected( context, "half", half::fromFloat( 1.0f ), "abc" );
        Test::expectTextRejected( context, "half", half::fromFloat( 1.0f ), "" );
        Test::expectTextRejected( context, "half2", half2::fromFloat2( float2{ 1.0f, 2.0f } ), "0.5" );
        Test::expectTextRejected( context, "half2", half2::fromFloat2( float2{ 1.0f, 2.0f } ), "0.5,1,2" );
        Test::expectTextRejected( context, "unorm16x2", unorm16x2::fromFloat2( float2{ 0.25f, 0.5f } ), "0.5,2" );
        Test::expectTextRejected( context, "OctahedralNormal", OctahedralNormal{}, "0.5,x" );
        Test::expectTextRejected( context, "RGB10A2", RGB10A2::fromPacked( 77u ), "0,0,0" );
    }

    // 경계 값과 앞뒤 공백은 받는다.
    const SerializeContext::TextReadFunction* pReadUnorm = context.findTextReader( hashed_string( "unorm8" ) );
    SW_REQUIRE_NOT_NULL( pReadUnorm );
    unorm8 value{};
    SW_EXPECT_TRUE( ( *pReadUnorm )( &value, " 1 " ) );
    SW_EXPECT_EQUAL( uint8{ 255 }, value.getRaw() );
    SW_EXPECT_TRUE( ( *pReadUnorm )( &value, "0" ) );
    SW_EXPECT_EQUAL( uint8{ 0 }, value.getRaw() );
}

/**
 * @brief [PackedValueSerializationTest] 인자 변환은 압축 타입을 글 · 숫자에서 받고, 성분이 하나면 숫자로 내보낸다
 * @details 콘솔 명령 · 기믹 배선은 값에 타입 이름을 붙여 인자 자리마다 바꾼다(`ReflectTypeOpsOf<T>::convert`). 범위를 넘는 값은 거절한다.
 */
SW_TEST_CASE( PackedValueSerializationTest, ArgumentConversionReadsAndWritesPackedValues )
{
    TaskValue converted;

    // 같은 이름 - 압축 타입의 이름은 표의 정규 이름이다.
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getReflectTypeName<unorm8x4>() == hashed_string( "unorm8x4" ) );
    SW_EXPECT_TRUE( ReflectBuiltinOf<OctahedralNormal>::kIndex == ReflectBuiltinIndex::kOctahedralNormal );

    // 글 -> half (숫자 글)
    SW_EXPECT_TRUE( ReflectTypeOpsOf<half>::convert( ReflectedValue::makeText( "0.5" ), converted ) );
    SW_EXPECT_EQUAL( half::fromFloat( 0.5f ).getBits(), converted.getValue<half>().getBits() );
    // float64 -> unorm8, 반올림하고 범위를 넘으면 거절한다.
    SW_EXPECT_TRUE( ReflectTypeOpsOf<unorm8>::convert( ReflectedValue::make( float64{ 0.5 } ), converted ) );
    SW_EXPECT_EQUAL( uint8{ 128 }, converted.getValue<unorm8>().getRaw() );
    SW_EXPECT_FALSE( ReflectTypeOpsOf<unorm8>::convert( ReflectedValue::make( float64{ 5.0 } ), converted ) );
    SW_EXPECT_FALSE( ReflectTypeOpsOf<half>::convert( ReflectedValue::make( float64{ 1.0e300 } ), converted ) );
    // 글 -> half2, 개수가 맞아야 한다.
    SW_EXPECT_TRUE( ReflectTypeOpsOf<half2>::convert( ReflectedValue::makeText( "0.25, 0.5" ), converted ) );
    const float2 pair = converted.getValue<half2>().toFloat2();
    SW_EXPECT_EQUAL( 0.25f, pair._x );
    SW_EXPECT_EQUAL( 0.5f, pair._y );
    SW_EXPECT_FALSE( ReflectTypeOpsOf<half2>::convert( ReflectedValue::makeText( "0.25" ), converted ) );
    // 성분이 여럿인 타입은 숫자 하나를 받지 않는다.
    SW_EXPECT_FALSE( ReflectTypeOpsOf<unorm8x4>::convert( ReflectedValue::make( float64{ 0.5 } ), converted ) );
    // half -> float32 (성분 하나는 숫자로 읽힌다)
    SW_EXPECT_TRUE( ReflectTypeOpsOf<float32>::convert( ReflectedValue::make( half::fromFloat( 1.5f ) ), converted ) );
    SW_EXPECT_EQUAL( 1.5f, converted.getValue<float32>() );
    // 무한대 half 는 숫자로 읽히지 않는다.
    SW_EXPECT_FALSE( ReflectTypeOpsOf<float32>::convert( ReflectedValue::make( half::fromBits( 0x7C00u ) ), converted ) );
    // 글로 보이기
    const string pairText = ReflectedValue::make( half2::fromFloat2( float2{ 0.25f, 0.5f } ) ).toText();
    SW_EXPECT_EQUAL( string( "0.25, 0.5" ), pairText ); // 성분마다 가장 짧은 왕복 표기
    const string unitText = ReflectedValue::make( unorm8::fromRaw( 255 ) ).toText();
    SW_EXPECT_EQUAL( string( "1" ), unitText );
}

/**
 * @brief [PackedValueSerializationTest] 쉼표 목록 글은 칸이 정확히 맞아야 읽히고, 거절하면 값을 그대로 둔다 — 벡터 · 쿼터니언 · 행렬도 같다
 * @details `float3` 가 `1,2,3,4` 를 받아 네 번째 칸을 버리면 잘못 적은 데이터가 말없이 읽힌다.
 */
SW_TEST_CASE( PackedValueSerializationTest, NumberListRejectsExtraAndMissingCells )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    using Test                     = PackedTypeSerializationTestInternal;

    const float3 original{ 7.0f, 8.0f, 9.0f };
    Test::expectTextRejected( context, "float3", original, "1,2,3,4" );
    Test::expectTextRejected( context, "float3", original, "1,2,3," );
    Test::expectTextRejected( context, "float3", original, "1,2" );
    Test::expectTextRejected( context, "float3", original, "1,2,x" ); // 앞 칸을 읽은 뒤 거절해도 값은 그대로다
    Test::expectTextRejected( context, "float2", float2{ 7.0f, 8.0f }, "1,2,3" );
    Test::expectTextRejected( context, "float4", float4{ 7.0f, 8.0f, 9.0f, 10.0f }, "1,2,3,4,5" );
    Test::expectTextRejected( context, "quaternion", quaternion{}, "0,0,0,1,1" );
    Test::expectTextRejected( context, "float4x4", float4x4{}, "1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1,1" );

    const SerializeContext::TextReadFunction* pReadFloat3 = context.findTextReader( hashed_string( "float3" ) );
    SW_REQUIRE_NOT_NULL( pReadFloat3 );
    float3 value{};
    SW_EXPECT_TRUE( ( *pReadFloat3 )( &value, "1, 2 ,3" ) );
    SW_EXPECT_EQUAL( 1.0f, value._x );
    SW_EXPECT_EQUAL( 2.0f, value._y );
    SW_EXPECT_EQUAL( 3.0f, value._z );
}

/**
 * @brief [PackedValueSerializationTest] 무한대 · NaN · int64 범위 밖의 실수는 정수 변환을 거치지 않고 거절된다
 * @details `static_cast<int64>` 는 범위 밖과 NaN 에서 정의되지 않는다 — 변환은 범위 · 유한 검사 뒤에만 한다.
 */
SW_TEST_CASE( PackedValueSerializationTest, FloatArgumentConversionRejectsNonFiniteAndOutOfRange )
{
    TaskValue            converted;
    const float64        infinity = std::numeric_limits<float64>::infinity();
    const float64        nan      = std::numeric_limits<float64>::quiet_NaN();
    const ReflectedValue arrBad[] = { ReflectedValue::make( infinity ), ReflectedValue::make( -infinity ), ReflectedValue::make( nan ),
                                      ReflectedValue::make( std::numeric_limits<float32>::infinity() ), ReflectedValue::make( std::numeric_limits<float32>::quiet_NaN() ) };
    for ( const ReflectedValue& bad : arrBad )
    {
        SW_EXPECT_FALSE( ReflectTypeOpsOf<int32>::convert( bad, converted ) );
        SW_EXPECT_FALSE( ReflectTypeOpsOf<int64>::convert( bad, converted ) );
        SW_EXPECT_FALSE( ReflectTypeOpsOf<uint64>::convert( bad, converted ) );
        SW_EXPECT_FALSE( ReflectTypeOpsOf<half>::convert( bad, converted ) );
    }
    // int64 범위 밖의 유한값은 정수가 아닌 숫자로만 읽혀 정수 자리가 거절하고, 실수 자리는 받는다.
    SW_EXPECT_FALSE( ReflectTypeOpsOf<int64>::convert( ReflectedValue::make( float64{ 1.0e300 } ), converted ) );
    SW_EXPECT_FALSE( ReflectTypeOpsOf<int64>::convert( ReflectedValue::make( float64{ 9223372036854775808.0 } ), converted ) );
    SW_EXPECT_TRUE( ReflectTypeOpsOf<float64>::convert( ReflectedValue::make( float32{ 1.0e30f } ), converted ) );
    // 범위 안의 정수 값은 그대로 받는다.
    SW_EXPECT_TRUE( ReflectTypeOpsOf<int32>::convert( ReflectedValue::make( float64{ -42.0 } ), converted ) );
    SW_EXPECT_EQUAL( int32{ -42 }, converted.getValue<int32>() );
    SW_EXPECT_FALSE( ReflectTypeOpsOf<int32>::convert( ReflectedValue::make( float64{ 0.5 } ), converted ) );
}

/**
 * @brief [PackedValueSerializationTest] 내장 타입의 갈래(숫자 · 글 · 불리언 · 그 밖)는 표에서 나오고, 압축 타입은 성분이 하나일 때만 숫자다
 * @details 스키마 이주와 UI 바인딩이 같은 갈래를 본다. 압축 타입을 이름 목록에 더하지 않아도 분류가 따라온다.
 */
SW_TEST_CASE( PackedValueSerializationTest, BuiltinClassFollowsTheTable )
{
    const auto getClassOf = []( const utf8* pName )
    { return ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinInfo::findBuiltinIndex( hashed_string( pName ), engine::EngineScopeUtil::getSubsystem<TypeRegistry>() ) ); };
    for ( const utf8* pName : { "int8", "uint64", "float32", "float64", "half", "unorm8", "unorm16", "snorm8", "snorm16" } )
    {
        SW_EXPECT_TRUE_MSG( getClassOf( pName ) == ReflectBuiltinType::Number, pName );
    }
    for ( const utf8* pName : { "half2", "half3", "half4", "unorm8x4", "snorm8x4", "unorm16x2", "snorm16x2", "snorm16x4", "OctahedralNormal", "RGB10A2", "float2", "float3",
                                "float4", "float4x4", "quaternion", "int2", "TagID", "ComponentHandle", "atomic_bool" } )
    {
        SW_EXPECT_TRUE_MSG( getClassOf( pName ) == ReflectBuiltinType::Other, pName );
    }
    SW_EXPECT_TRUE( getClassOf( "bool" ) == ReflectBuiltinType::Bool );
    SW_EXPECT_TRUE( getClassOf( "string" ) == ReflectBuiltinType::Text );
    SW_EXPECT_TRUE( getClassOf( "hashed_string" ) == ReflectBuiltinType::Text );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( ReflectBuiltinIndex::kNone ) == ReflectBuiltinType::Other );
}

/**
 * @brief [PackedValueSerializationTest] 값 하나를 숫자로 읽는 길(`readNumber` · `readInteger`)은 내장 타입 표에서 나온다 — 범위 검사 · EditCondition · 탐침이 함께 쓴다
 * @details 예전에는 부르는 곳마다 타입 이름 글 사슬이라 float 이 빠지고 uint64 를 int64 로 읽고 압축 타입의 Min · Max 가 조용히 통과했다.
 */
SW_TEST_CASE( PackedValueSerializationTest, ReadNumberFollowsTheBuiltinTable )
{
    const auto getIndexOf = []( const utf8* pName )
    {
        const ReflectBuiltinIndex builtinIndex = ReflectBuiltinInfo::findBuiltinIndex( hashed_string( pName ), engine::EngineScopeUtil::getSubsystem<TypeRegistry>() );
        SW_ASSERT( builtinIndex != ReflectBuiltinIndex::kNone );
        return builtinIndex;
    };
    float64 number{ 0.0 };
    int64   integer{ 0 };

    // 실수 · 큰 uint64 는 값 그대로 숫자다.
    const float32 floatValue = 2.5f;
    SW_EXPECT_TRUE( ReflectBuiltinInfo::readNumber( getIndexOf( "float32" ), &floatValue, number ) );
    SW_EXPECT_EQUAL( 2.5, number );
    const uint64 bigValue = 1ull << 63;
    SW_EXPECT_TRUE( ReflectBuiltinInfo::readNumber( getIndexOf( "uint64" ), &bigValue, number ) );
    SW_EXPECT_EQUAL( 9223372036854775808.0, number );

    // 성분이 하나인 압축 타입은 숫자다 - 범위 검사가 이제 이 값을 본다.
    const half halfValue = half::fromFloat( 0.75f );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::readNumber( getIndexOf( "half" ), &halfValue, number ) );
    SW_EXPECT_EQUAL( 0.75, number );
    const unorm8 unitValue = unorm8::fromRaw( 255 );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::readNumber( getIndexOf( "unorm8" ), &unitValue, number ) );
    SW_EXPECT_EQUAL( 1.0, number );

    // 숫자가 아닌 갈래(bool · 글 · 성분이 여럿인 압축 타입)와 표 밖 자리는 읽지 않고 값을 그대로 둔다.
    number                = -1.0;
    const bool   bFlag     = true;
    const string text     = "3";
    const half2  halfPair = half2::fromFloat2( float2{ 0.25f, 0.5f } );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::readNumber( getIndexOf( "bool" ), &bFlag, number ) );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::readNumber( getIndexOf( "string" ), &text, number ) );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::readNumber( getIndexOf( "half2" ), &halfPair, number ) );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::readNumber( ReflectBuiltinIndex::kNone, &floatValue, number ) );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::readNumber( getIndexOf( "float32" ), nullptr, number ) );
    SW_EXPECT_EQUAL( -1.0, number );

    // 정수판은 정수 · bool 만 읽는다. 실수 · 압축 타입은 소수부를 버리지 않게 거절한다.
    const int16 smallValue = -7;
    SW_EXPECT_TRUE( ReflectBuiltinInfo::readInteger( getIndexOf( "int16" ), &smallValue, integer ) );
    SW_EXPECT_EQUAL( int64{ -7 }, integer );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::readInteger( getIndexOf( "bool" ), &bFlag, integer ) );
    SW_EXPECT_EQUAL( int64{ 1 }, integer );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::readInteger( getIndexOf( "float32" ), &floatValue, integer ) );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::readInteger( getIndexOf( "half" ), &halfValue, integer ) );

    // 글 갈래는 표의 서식으로 보인다(탐침 `Object.Property` 의 글).
    SW_EXPECT_EQUAL( string( "3" ), ReflectBuiltinInfo::formatBuiltin( getIndexOf( "string" ), &text ) );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::formatBuiltin( ReflectBuiltinIndex::kNone, &text ).empty() );
}

/**
 * @brief [PackedValueSerializationTest] 숫자 쓰기(`writeNumber`)는 정수를 반올림하고, 그 타입이 담지 못하는 값은 쓰지 않는다 — 시퀀서 프로퍼티 트랙이 이 길이다
 * @details 예전 시퀀서는 float32 · int32 이름만 받았고 int32 로 바꿀 때 범위를 보지 않았다.
 */
SW_TEST_CASE( PackedValueSerializationTest, WriteNumberRoundsAndRejectsWhatTheTypeCannotHold )
{
    const auto getIndexOf = []( const utf8* pName )
    {
        const ReflectBuiltinIndex builtinIndex = ReflectBuiltinInfo::findBuiltinIndex( hashed_string( pName ), engine::EngineScopeUtil::getSubsystem<TypeRegistry>() );
        SW_ASSERT( builtinIndex != ReflectBuiltinIndex::kNone );
        return builtinIndex;
    };

    // 정수는 가장 가까운 정수로, 범위 밖은 거절하고 값을 그대로 둔다.
    int16 smallValue = 0;
    SW_EXPECT_TRUE( ReflectBuiltinInfo::writeNumber( getIndexOf( "int16" ), &smallValue, 2.6 ) );
    SW_EXPECT_EQUAL( int16{ 3 }, smallValue );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::writeNumber( getIndexOf( "int16" ), &smallValue, 40000.0 ) );
    SW_EXPECT_EQUAL( int16{ 3 }, smallValue );
    uint8 byteValue = 7;
    SW_EXPECT_FALSE( ReflectBuiltinInfo::writeNumber( getIndexOf( "uint8" ), &byteValue, -1.0 ) );
    SW_EXPECT_EQUAL( uint8{ 7 }, byteValue );
    // int64 의 상한(2^63)은 열린 끝이다 - float64 로는 max + 1 이 2^63 으로 접힌다.
    int64 wideValue = 0;
    SW_EXPECT_FALSE( ReflectBuiltinInfo::writeNumber( getIndexOf( "int64" ), &wideValue, 9223372036854775808.0 ) );

    // 실수 · 성분이 하나인 압축 타입
    float32 floatValue = 0.0f;
    SW_EXPECT_TRUE( ReflectBuiltinInfo::writeNumber( getIndexOf( "float32" ), &floatValue, 1.25 ) );
    SW_EXPECT_EQUAL( 1.25f, floatValue );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::writeNumber( getIndexOf( "float32" ), &floatValue, 1.0e300 ) );
    unorm8 unitValue = unorm8::fromRaw( 0 );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::writeNumber( getIndexOf( "unorm8" ), &unitValue, 1.0 ) );
    SW_EXPECT_EQUAL( uint8{ 255 }, unitValue.getRaw() );
    SW_EXPECT_FALSE( ReflectBuiltinInfo::writeNumber( getIndexOf( "unorm8" ), &unitValue, 2.0 ) );
    SW_EXPECT_EQUAL( uint8{ 255 }, unitValue.getRaw() );

    // 숫자가 아닌 갈래는 쓰지 않는다.
    bool bFlag = false;
    SW_EXPECT_FALSE( ReflectBuiltinInfo::writeNumber( getIndexOf( "bool" ), &bFlag, 1.0 ) );
    SW_EXPECT_FALSE( bFlag );
}

/**
 * @brief [PackedValueSerializationTest] 각(`Radians`)은 메모리 · 이진이 라디안이고 글 · 숫자(범위 경계 · 시퀀서 쓰기)는 도다
 * @details 데이터 작성자가 보는 단위는 하나다 — XML 의 `2.5` 는 2.5 도이고, 다시 쓰면 `2.5` 다. `Min = 0, Max = 90` 같은 경계도 도로 견준다.
 */
SW_TEST_CASE( PackedValueSerializationTest, RadiansIsDegreesOutsideAndRadiansInside )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    using Test                     = PackedTypeSerializationTestInternal;

    Test::expectBinaryRoundTrip( context, "Radians", Radians::fromRadians( 0.123456789f ) );
    Test::expectBinaryRoundTrip( context, "EulerAngles", EulerAnglesTestAccess::fromRadians( float3{ 0.1f, -0.2f, 0.3f } ) );

    const SerializeContext::TextReadFunction*  pReader = context.findTextReader( hashed_string( "Radians" ) );
    const SerializeContext::TextWriteFunction* pWriter = context.findTextWriter( hashed_string( "Radians" ) );
    SW_REQUIRE_NOT_NULL( pReader );
    SW_REQUIRE_NOT_NULL( pWriter );
    Radians angle{};
    SW_EXPECT_TRUE( ( *pReader )( &angle, "2.5" ) );
    SW_EXPECT_TRUE( angle == Radians::fromDegrees( 2.5f ) );
    SW_EXPECT_EQUAL( string( "2.5" ), ( *pWriter )( &angle ) );
    SW_EXPECT_TRUE( ( *pReader )( &angle, "180" ) );
    SW_EXPECT_NEAR( MathUtil::kPi, angle.radians(), 1e-6f );
    SW_EXPECT_EQUAL( string( "180" ), ( *pWriter )( &angle ) );
    SW_EXPECT_LOG( "Serialization.PackedValueOutOfRange" ); // 도 범위(±1e6)를 넘는 글은 이유를 남기고 거절한다
    Test::expectTextRejected( context, "Radians", Radians::fromDegrees( 10.0f ), "1e9" );
    Test::expectTextRejected( context, "Radians", Radians::fromDegrees( 10.0f ), "ten" );

    const SerializeContext::TextReadFunction* pEulerReader = context.findTextReader( hashed_string( "EulerAngles" ) );
    SW_REQUIRE_NOT_NULL( pEulerReader );
    EulerAngles euler{};
    SW_EXPECT_TRUE( ( *pEulerReader )( &euler, "0 -90 2.5" ) ); // 손으로 쓰는 파일은 공백으로도 가른다
    SW_EXPECT_TRUE( euler == EulerAngles::fromDegrees( float3{ 0.0f, -90.0f, 2.5f } ) );

    const ReflectBuiltinIndex index = ReflectBuiltinInfo::findBuiltinIndex( hashed_string( "Radians" ), engine::EngineScopeUtil::getSubsystem<TypeRegistry>() );
    SW_REQUIRE_TRUE( index != ReflectBuiltinIndex::kNone );
    SW_EXPECT_TRUE( ReflectBuiltinInfo::getBuiltinType( index ) == ReflectBuiltinType::Number );
    const Radians right = Radians::fromDegrees( 90.0f );
    float64       number{ 0.0 };
    SW_EXPECT_TRUE( ReflectBuiltinInfo::readNumber( index, &right, number ) );
    SW_EXPECT_EQUAL( 90.0, number );
    Radians written{};
    SW_EXPECT_TRUE( ReflectBuiltinInfo::writeNumber( index, &written, 45.0 ) );
    SW_EXPECT_TRUE( written == Radians::fromDegrees( 45.0f ) );
}

/**
 * @brief [PackedValueSerializationTest] 정수 좌표(`int2`)는 정수 둘로 왕복하고, 소수 · float32 가 정확히 못 담는 크기(±(2^24 - 1) 밖)는 거절한다
 * @details 성분 규칙이 float32 를 지나므로 범위 밖을 받으면 다른 정수로 말없이 바뀐다 — 셀 좌표가 옆 칸으로 옮겨진다.
 */
SW_TEST_CASE( PackedValueSerializationTest, Int2KeepsExactIntegersAndRejectsFractions )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    using Test                     = PackedTypeSerializationTestInternal;

    Test::expectBinaryRoundTrip( context, "int2", int2{ -16777215, 16777215 } );
    Test::expectTextRoundTrip( context, "int2", int2{ 3, -7 } );
    const SerializeContext::TextReadFunction*  pReader = context.findTextReader( hashed_string( "int2" ) );
    const SerializeContext::TextWriteFunction* pWriter = context.findTextWriter( hashed_string( "int2" ) );
    SW_REQUIRE_NOT_NULL( pReader );
    SW_REQUIRE_NOT_NULL( pWriter );
    int2 cell{};
    SW_EXPECT_TRUE( ( *pReader )( &cell, "12,-5" ) );
    SW_EXPECT_EQUAL( 12, cell._x );
    SW_EXPECT_EQUAL( -5, cell._y );
    SW_EXPECT_EQUAL( string( "12,-5" ), ( *pWriter )( &cell ) );
    SW_EXPECT_LOG( "Serialization.PackedValueOutOfRange" ); // 소수와 범위 밖은 이유를 남기고 거절한다
    Test::expectTextRejected( context, "int2", int2{ 1, 2 }, "2.5,1" );
    Test::expectTextRejected( context, "int2", int2{ 1, 2 }, "16777216,0" );
    Test::expectTextRejected( context, "int2", int2{ 1, 2 }, "1" );
}

/**
 * @brief [PackedValueSerializationTest] 적는 색(`SRGBColor`)은 `r,g,b,a` 넷으로 왕복하고, sRGB 범위(0~1) 밖과 성분 셋(`float3` 시절 글)은 거절한다
 * @details 범위 밖을 받으면 HDR 색이 적는 색 칸에 들어온 것이다 — 그런 색은 선형 `float4` 칸이다.
 */
SW_TEST_CASE( PackedValueSerializationTest, SrgbColorKeepsFourChannelsInUnitRange )
{
    const SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    using Test                     = PackedTypeSerializationTestInternal;

    Test::expectBinaryRoundTrip( context, "SRGBColor", SRGBColor{ 0.1f, 0.2f, 0.3f, 0.4f } );
    Test::expectTextRoundTrip( context, "SRGBColor", SRGBColor{ 0.484529f, 0.634253f, 0.34919f, 1.0f } );
    const SerializeContext::TextReadFunction* pReader = context.findTextReader( hashed_string( "SRGBColor" ) );
    SW_REQUIRE_NOT_NULL( pReader );
    SRGBColor color{};
    SW_EXPECT_TRUE( ( *pReader )( &color, "0.5 0.25 1 0.75" ) );
    SW_EXPECT_TRUE( color == SRGBColor( 0.5f, 0.25f, 1.0f, 0.75f ) );
    SW_EXPECT_LOG( "Serialization.PackedValueOutOfRange" );
    Test::expectTextRejected( context, "SRGBColor", SRGBColor{}, "1.5,0,0,1" );
    Test::expectTextRejected( context, "SRGBColor", SRGBColor{}, "0.5,0.5,0.5" );
}

SW_TEST_FILE_END()
