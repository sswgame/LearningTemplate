// PackConfig — 팩 쿠킹 설정의 칸 사이 규칙(블록 크기 2 의 거듭제곱 · 코덱별 레벨 · 청크 이름)과 메모리 상한, 팩 저장 설정의 `.dds` 가 읽을 때 걸린다(nogpu). 쿠킹이 한참 진행된 뒤 쓰기(`PackStreamWriter::open`)에서 지지 않게 한다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/Pack/PackConfig.h"
#include "Engine/System/Config/Pack/PackStorageSettings.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestPackConfig )

using namespace sw;

namespace
{
    /** @brief 저장소의 팩 설정에서 `_compression` 칸 하나를 바꾼 글입니다. 읽지 못하면 빈 글입니다(부르는 쪽의 읽기가 진다). */
    string makePackConfigJSON( const utf8* pKey, uint64 value )
    {
        string text;
        if ( FileUtil::readTextFile( ProcessRoots::get()._project.join( PackConfig::kConfigFile.getPath() ), text ).has_value() == false )
            return string();
        JSONDocument document;
        if ( document.parse( text, "PackConfig.json" ) == false )
            return string();
        document.getRoot().get( "_compression" ).set( pKey ).setUint( value );
        return document.dump().value_or( string() );
    }
} // namespace

/**
 * @brief [PackConfigTest] 범위 안이지만 2 의 거듭제곱이 아닌 블록 크기는 설정 읽기가 거절한다
 * @details 변이: `PackConfig::validate` 가 `_compression.validate` 를 부르지 않으면 셋째 단언이 진다.
 */
SW_TEST_CASE( PackConfigTest, BlockSizeMustBeAPowerOfTwo )
{
    SW_REQUIRE_TRUE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_blockSize", kPackMinBlockSize ), "min block" ).has_value() );
    SW_REQUIRE_TRUE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_blockSize", kPackMaxBlockSize ), "max block" ).has_value() );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_blockSize", kPackMinBlockSize * 3 ), "three blocks" ).has_value() );
}

/** @brief [PackConfigTest] 쓰기 창 · 코덱 레벨은 상한이 있다 — 쓰기의 메모리가 설정 값의 몇 배라 끝없이 키우지 못한다 */
SW_TEST_CASE( PackConfigTest, WriteWindowAndLevelHaveAnUpperBound )
{
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" ); // 안쪽 칸이 범위 밖이면 바깥 칸 `_compression` 이 통째로 읽지 못한 값으로 남는다
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_writeWindowBytes", uint64{ 1 } << 40 ), "huge window" ).has_value() );
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_level", 23 ), "level 23" ).has_value() );
}

/**
 * @brief [PackConfigTest] 레벨 상한은 코덱마다 다르다 — 저장소 설정의 Zlib 은 9 까지 받고 10 은 설정 읽기가 거절한다(`deflateInit` 이 거절하기 전에)
 * @details 변이: `PackCompressionSettings::validate` 가 레벨을 보지 않으면 둘째 단언이 진다. 표 자체는 라이브러리 상수와 코덱 TU 의 `static_assert` 로 맞춘다.
 */
SW_TEST_CASE( PackConfigTest, LevelFollowsTheCodecRange )
{
    constexpr uint64           kZlibMax = static_cast<uint64>( CompressionCodecKindInfo::kMaxZlibLevel );
    const expected<PackConfig> atMax    = ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_level", kZlibMax ), "zlib max" );
    SW_REQUIRE_TRUE( atMax.has_value() );
    SW_REQUIRE_TRUE( atMax->_compression._codec == CompressionCodecKind::Zlib ); // 저장소 설정의 코덱이 바뀌면 아래 단언이 다른 까닭으로 진다
    // 형식 검사는 로그 없이 오류 값으로 돌아온다(`parseConfig`). 범위(`Max = 22`) 안이라 읽기 로그도 없다.
    SW_EXPECT_FALSE( ConfigSubsystem::parseConfig<PackConfig>( makePackConfigJSON( "_level", kZlibMax + 1 ), "zlib above max" ).has_value() );

    SW_EXPECT_TRUE( CompressionCodecKindInfo::isLevelSupported( CompressionCodecKind::Zstd, CompressionCodecKindInfo::kMaxZstdLevel ) );
    SW_EXPECT_FALSE( CompressionCodecKindInfo::isLevelSupported( CompressionCodecKind::LZ4, CompressionCodecKindInfo::kMaxLZ4Level + 1 ) );
    SW_EXPECT_FALSE( CompressionCodecKindInfo::isLevelSupported( CompressionCodecKind::None, 1 ) );
    SW_EXPECT_FALSE( CompressionCodecKindInfo::isLevelSupported( CompressionCodecKind::Zlib, -1 ) );
}

/**
 * @brief [PackConfigTest] 청크 이름 규칙(글자 · 숫자 · `_` · `-`, 대소문자 무시로 겹치지 않음)을 설정 읽기가 본다 — 쿠커의 나누기까지 가서 지지 않는다
 * @details 변이: `PackConfig::validate` 가 `_split.validate` 를 부르지 않거나 겹침을 대소문자를 가려 보면 센 수가 어긋난다.
 */
SW_TEST_CASE( PackConfigTest, ChunkNamesAreCheckedOnRead )
{
    PackSplitSettings split;
    for ( const utf8* pName : { "streaming_audio", "Streaming_Audio", "bad name", "" } )
    {
        PackChunkRule rule;
        rule._name = pName;
        split._listChunkRule.push_back( rule );
    }
    ValidationContext context( "chunk names" );
    split.validate( context );
    SW_EXPECT_EQUAL( 3u, ValidationContextTestAccess::countWithLogID( context, "PackConfig.ChunkNameInvalid" ) );
    SW_EXPECT_TRUE( PackChunkRule::isValidName( "scene-hub_01" ) );
}

/**
 * @brief [PackConfigTest] 팩 저장 설정은 범위로 읽는 텍스처(`.dds`, 대소문자 무시)를 압축 없이 담아야 한다 — 빠지면 쿠킹이 텍스처마다 지기 전에 설정 읽기가 거절한다
 * @details 변이: `PackStorageSettings::validate` 가 `kRangeReadExtension` 을 보지 않으면 첫 단언이 진다.
 */
SW_TEST_CASE( PackConfigTest, StorageSettingsMustStoreRangeReadTextures )
{
    PackStorageSettings withoutTexture;
    withoutTexture._listStoredExtension = { ".ogg" };
    ValidationContext missing( "without dds" );
    withoutTexture.validate( missing );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( missing, "PackStorageSettings.RangeReadNotStored" ) );

    PackStorageSettings withTexture;
    withTexture._listStoredExtension = { ".ogg", ".DDS" };
    ValidationContext present( "with dds" );
    withTexture.validate( present );
    SW_EXPECT_FALSE( present.hasError() );
}

SW_TEST_FILE_END()
