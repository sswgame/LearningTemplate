#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/Pack/PackHeader.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEnumNameCache )

using namespace sw;

// EnumNameTest — 리플렉션 `ENUM()` 열거자 이름: 빈틈없는 열거형(목록 인덱스) · 빈틈 있는 열거형(맵), 범위 밖 · 등록 안 된 열거형의 대신 이름,
// 찾기(`EnumNameCache::findEnumName`)의 nullptr, 이름 → 값(비트플래그 `A|B` 포함). 팩 열거형과 Foundation 열거형(`CompressionCodecType`)을 쓴다(nogpu).

/**
 * @brief [EnumNameTest] 빈틈없는 열거형은 값마다 열거자 이름이고, 범위 밖은 `Unknown` 이다
 */
SW_TEST_CASE( EnumNameTest, DenseEnumNamesByIndex )
{
    SW_EXPECT_EQUAL( string( "Sorted" ), string( EnumNameCache::getEnumName( PackLayoutMode::Sorted ) ) );
    SW_EXPECT_EQUAL( string( "Slot" ), string( EnumNameCache::getEnumName( PackLayoutMode::Slot ) ) );
    SW_EXPECT_EQUAL( string( EnumNameCache::kUnknownName ), string( EnumNameCache::getEnumName( static_cast<PackLayoutMode>( 2 ) ) ) );
}

/**
 * @brief [EnumNameTest] 빈틈 있는 열거형(None..Zlib, Custom = 255)은 적은 값만 이름이 있고, 빈 값은 `Unknown` · 찾기는 nullptr 이다
 */
SW_TEST_CASE( EnumNameTest, SparseEnumNamesOnlyDeclaredValues )
{
    SW_EXPECT_EQUAL( string( "Zlib" ), string( EnumNameCache::getEnumName( CompressionCodecType::Zlib ) ) );
    SW_EXPECT_EQUAL( string( "Custom" ), string( EnumNameCache::getEnumName( CompressionCodecType::Custom ) ) );
    SW_EXPECT_EQUAL( string( EnumNameCache::kUnknownName ), string( EnumNameCache::getEnumName( static_cast<CompressionCodecType>( 7 ) ) ) );

    const hashed_string& fullyQualifiedName  = ReflectTypeName::typeFullyQualifiedName<CompressionCodecType>();
    const utf8*          pLZ4 = EnumNameCache::findEnumName( fullyQualifiedName, 2 );
    SW_REQUIRE_TRUE( pLZ4 != nullptr );
    SW_EXPECT_EQUAL( string( "LZ4" ), string( pLZ4 ) );
    SW_EXPECT_TRUE( EnumNameCache::findEnumName( fullyQualifiedName, 7 ) == nullptr );
}

/**
 * @brief [EnumNameTest] 등록되지 않은 열거형 이름은 찾기가 nullptr 이다
 */
SW_TEST_CASE( EnumNameTest, UnregisteredEnumHasNoNames )
{
    const hashed_string unknownFullyQualifiedName( "sw::EnumNameTestNoSuchEnum" );
    SW_EXPECT_TRUE( EnumNameCache::findEnumName( unknownFullyQualifiedName, 0 ) == nullptr );
}

/**
 * @brief [EnumNameTest] 이름 → 값은 열거자 철자 그대로만 받고, 비트플래그는 `A|B` 를 합친 값으로 읽는다
 */
SW_TEST_CASE( EnumNameTest, NamesParseBackToValues )
{
    const optional<CompressionCodecType> codec = EnumNameCache::tryParseEnum<CompressionCodecType>( "Zstd" );
    SW_REQUIRE_TRUE( codec.has_value() );
    SW_EXPECT_TRUE( *codec == CompressionCodecType::Zstd );
    SW_EXPECT_FALSE( EnumNameCache::tryParseEnum<CompressionCodecType>( "Brotli" ).has_value() );
    SW_EXPECT_FALSE( EnumNameCache::tryParseEnum<CompressionCodecType>( "zstd" ).has_value() ); // 철자 그대로만 — 대소문자가 다르면 모르는 이름
    SW_EXPECT_FALSE( EnumNameCache::tryParseEnum<CompressionCodecType>( "" ).has_value() );

    const optional<PackFlag> flags = EnumNameCache::tryParseEnum<PackFlag>( "HasStringPool|HasCRC32" );
    SW_REQUIRE_TRUE( flags.has_value() );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( *flags ) );
    SW_EXPECT_FALSE( EnumNameCache::tryParseEnum<PackFlag>( "HasStringPool|Bogus" ).has_value() ); // 아는 토큰만 남기지 않는다
    SW_EXPECT_EQUAL( string( "Encrypted" ), string( EnumNameCache::getEnumName( PackFlag::Encrypted ) ) );
}

SW_TEST_FILE_END()
