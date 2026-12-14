// 임포트 규칙 JSON 이 `PROPERTY` 스키마(`JSONFields`)로 읽히는지 본다 — 적은 키만 읽기(프리셋 상속), 모르는 키 · 값 · 범위 거절.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"

#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestImportConfigRead )

namespace
{
    sw::AssetImportOverride makeOverride( const char* pKey, const char* pValue )
    {
        sw::AssetImportOverride item;
        item._key   = pKey;
        item._value = pValue;
        return item;
    }
} // namespace

/**
 * @brief [ImportConfigReadTest] 프리셋을 물려받은 규칙은 적은 키만 덮어쓰고, 안쪽 구조체(`filter`)와 열거 이름을 읽는다.
 */
SW_TEST_CASE( ImportConfigReadTest, TextureRuleOverridesOnlyWrittenKeys )
{
    sw::editor::TextureImportConfig config;
    SW_REQUIRE_TRUE( config.load( R"({
        "presets": { "Base": { "format": "BC5", "sRGB": false, "swizzle": "BGRA" } },
        "rules": [ { "name": "Normal", "inherits": "Base", "generateMips": false, "filter": { "includePatterns": ["*_n.*"], "excludePaths": ["ui/"] } } ]
    })",
                                  sw::SerializeFormat::JSON ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, config.getRules().size() );
    const sw::editor::TextureImportRule& rule = config.getRules()[0];
    SW_EXPECT_TRUE( rule._format == sw::editor::TextureImportFormat::BC5 );
    SW_EXPECT_TRUE( rule._swizzle == sw::editor::TextureSwizzle::BGRA );
    SW_EXPECT_TRUE( rule._bSRGB == SW_FALSE );
    SW_EXPECT_TRUE( rule._bGenerateMips == SW_FALSE );
    SW_EXPECT_EQUAL( size_t{ 1 }, rule._filter._listIncludePattern.size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, rule._filter._listExcludePath.size() );
    SW_EXPECT_TRUE( rule._filter.matchesPath( "raw/game/textures/brick_n.png" ) );
    SW_EXPECT_FALSE( rule._filter.matchesPath( "game/ui/brick_n.png" ) );
}

/**
 * @brief [ImportConfigReadTest] 규칙 파일이 없으면 기본 규칙으로 넘어가지 않고 오류다 — 에디터 핫 리로드와 헤드리스 임포트가 같은 답을 받는다.
 */
SW_TEST_CASE( ImportConfigReadTest, MissingRuleFilesAreErrors )
{
    const sw::AbsolutePath missing = sw::test::makeScratchPath( "NoImportConfig.json" );
    SW_EXPECT_LOG( "TextureImportConfig.FailedReadTextureImportConfigFile" );
    sw::editor::TextureImportConfig textureConfig;
    SW_EXPECT_FALSE( textureConfig.loadFromFile( missing ) );
    SW_EXPECT_LOG( "ModelImportConfig.FailedReadModelImportConfigFile" );
    sw::editor::ModelImportConfig modelConfig;
    SW_EXPECT_FALSE( modelConfig.loadFromFile( missing ) );
}

/**
 * @brief [ImportConfigReadTest] 모르는 키(바깥 · 안쪽)와 모르는 열거 이름은 설정 전체의 오류이고 규칙을 남기지 않는다.
 */
SW_TEST_CASE( ImportConfigReadTest, UnknownKeysAndNamesFailTheLoad )
{
    sw::editor::TextureImportConfig config;
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "generate_mips": false } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "filter": { "include_patterns": ["*"] } } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "format": "BC2" } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_LOG( "JSONFields.UnknownKey" );
    SW_EXPECT_FALSE( config.load( R"({ "rule": [] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_TRUE( config.getRules().empty() );
}

/**
 * @brief [ImportConfigReadTest] sRGB 짝이 없는 형식(BC4 · BC5 · BC6H · R8 · 실수)에 sRGB 를 켠 규칙 · 서술 예외는 읽기 오류다. 짝이 있는 형식은 sRGB 를 받는다.
 */
SW_TEST_CASE( ImportConfigReadTest, SRGBNeedsAFormatWithAnSRGBPair )
{
    using sw::editor::TextureImportFormat;
    using sw::editor::TextureImportFormatTable;
    SW_EXPECT_TRUE( TextureImportFormatTable::hasSRGBPair( TextureImportFormat::BC1 ) );
    SW_EXPECT_TRUE( TextureImportFormatTable::hasSRGBPair( TextureImportFormat::BC7 ) );
    SW_EXPECT_TRUE( TextureImportFormatTable::hasSRGBPair( TextureImportFormat::B8G8R8A8 ) );
    const TextureImportFormat arrNoPair[] = { TextureImportFormat::BC4, TextureImportFormat::BC5, TextureImportFormat::BC6H, TextureImportFormat::R8, TextureImportFormat::R16G16B16A16Float };
    for ( const TextureImportFormat format : arrNoPair )
    {
        SW_EXPECT_FALSE( TextureImportFormatTable::hasSRGBPair( format ) );
    }

    sw::editor::TextureImportConfig config;
    SW_EXPECT_LOG( "TextureImportConfig.SRGBWithoutPair" );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "name": "Normal", "format": "BC5", "filter": { "includePatterns": ["*_n.*"] } } ] })", sw::SerializeFormat::JSON ) ); // sRGB 기본값은 true
    SW_EXPECT_FALSE( config.load( R"({ "presets": { "Base": { "format": "BC4", "sRGB": true } }, "rules": [ { "name": "Mask", "inherits": "Base" } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_TRUE( config.getRules().empty() );

    SW_REQUIRE_TRUE( config.load( R"({ "rules": [ { "name": "Normal", "format": "BC5", "sRGB": false, "filter": { "includePatterns": ["*_n.*"] } }, { "name": "All", "format": "BC7" } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick_n.png", { makeOverride( "sRGB", "true" ) } ).hasError() );
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "format", R"("BC6H")" ) } ).hasError() );
    SW_EXPECT_FALSE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "format", R"("BC1")" ) } ).hasError() );
}

/**
 * @brief [ImportConfigReadTest] 틀린 규칙 파일로 다시 읽으면 false 이고 쓰던 프리셋 · 규칙이 그대로다(핫 리로드가 반쯤 읽은 표로 임포트하지 않는다).
 */
SW_TEST_CASE( ImportConfigReadTest, FailedReloadKeepsThePreviousRules )
{
    sw::editor::TextureImportConfig config;
    SW_REQUIRE_TRUE( config.load( R"({ "presets": { "Base": { "format": "BC7" } }, "rules": [ { "name": "Kept", "inherits": "Base" } ] })", sw::SerializeFormat::JSON ) );
    // 프리셋은 읽힌 뒤 규칙에서 진다 — 반쯤 읽은 새 프리셋도 남지 않아야 한다.
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_FALSE( config.load( R"({ "presets": { "Other": { "format": "BC1" } }, "rules": [ { "generate_mips": false } ] })", sw::SerializeFormat::JSON ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, config.getRules().size() );
    SW_EXPECT_EQUAL( sw::string( "Kept" ), config.getRules()[0]._name );
    SW_EXPECT_TRUE( config.getRules()[0]._format == sw::editor::TextureImportFormat::BC7 );
    SW_EXPECT_EQUAL( size_t{ 1 }, config.getPresets().size() );
    SW_EXPECT_TRUE( config.getPresets().find( "Other" ) == config.getPresets().end() );
}

/**
 * @brief [ImportConfigReadTest] 모델 규칙은 이름을 지정한 칸 · 고정 배열 · 벡터 글 · 안쪽 파쇄 설정을 읽고, 파쇄를 적으면 `_bFracture` 가 켜진다.
 */
SW_TEST_CASE( ImportConfigReadTest, ModelRuleReadsNamedArrayAndNestedProperties )
{
    sw::editor::ModelImportConfig config;
    SW_REQUIRE_TRUE( config.load( R"({ "rules": [ {
        "name": "A",
        "translation": [-2.0, 0.0, -1.5],
        "clips": ["Idle", "Run"],
        "importMaterials": false,
        "recenter": "BottomCenter",
        "fracture": { "pattern": "Slices", "volume": "Bounds", "pieces": 24, "levels": [4, 8], "slices": [2, 3, 4], "interiorColor": "0.5, 0.25, 0.75, 1", "impactPoint": "1, 2, 3" },
        "lods": [ { "triangleRatio": 0.5 }, { "triangleRatio": 0.25, "maxError": 0.05 } ]
    } ] })",
                                  sw::SerializeFormat::JSON ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, config.getRules().size() );
    const sw::editor::ModelImportRule& rule = config.getRules()[0];
    SW_EXPECT_NEAR( -2.0f, rule._arrTranslation[0], 1e-6 );
    SW_EXPECT_NEAR( -1.5f, rule._arrTranslation[2], 1e-6 );
    SW_EXPECT_EQUAL( size_t{ 2 }, rule._listClipName.size() );
    SW_EXPECT_TRUE( rule._bImportMaterials == SW_FALSE );
    SW_EXPECT_TRUE( rule._bImportAnimations == SW_TRUE );
    SW_EXPECT_TRUE( rule._recenter == sw::editor::ModelRecenter::BottomCenter );
    SW_EXPECT_TRUE( rule._bFracture == SW_TRUE );
    SW_EXPECT_TRUE( rule._fracture._pattern == sw::FracturePattern::Slices );
    SW_EXPECT_TRUE( rule._fracture._volume == sw::FractureVolume::Bounds );
    SW_EXPECT_EQUAL( 24u, rule._fracture._pieceCount );
    SW_EXPECT_EQUAL( size_t{ 2 }, rule._fracture._listLevelCount.size() );
    SW_EXPECT_EQUAL( 3u, rule._fracture._arrSliceCount[1] );
    SW_EXPECT_NEAR( 0.25f, rule._fracture._interiorColor._g, 1e-6 );
    SW_EXPECT_NEAR( 3.0f, rule._fracture._impactPoint._z, 1e-6 );
    SW_EXPECT_NEAR( 0.15f, rule._fracture._sliceJitter, 1e-6 ); // 적지 않은 칸은 초기값이다
    SW_REQUIRE_EQUAL( size_t{ 2 }, rule._listLOD.size() );
    SW_EXPECT_NEAR( 0.05f, rule._listLOD[1]._maxError, 1e-6 );
}

/**
 * @brief [ImportConfigReadTest] 범위 밖 값 · 길이가 틀린 고정 배열 · 모르는 코덱 · 커지는 LOD 는 설정 오류다.
 */
SW_TEST_CASE( ImportConfigReadTest, ModelRuleRejectsBadValues )
{
    sw::editor::ModelImportConfig config;
    SW_EXPECT_LOG( "JSONFields.ValueOutOfRange" );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "animationSampleRate": 0 } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "fracture": { "levels": [0] } } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "fracture": { "sliceJitter": 0.9 } } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "translation": [1, 2] } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_LOG( "ModelImportConfig.ModelImportConfigRuleUnknownAnimation" );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "animationCodec": "nope" } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_LOG( "ModelImportConfig.EntryNeedsNumbersTriangle" );
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "lods": [ { "triangleRatio": 0.2 }, { "triangleRatio": 0.4 } ] } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_TRUE( config.getRules().empty() );
}

/**
 * @brief [ModelImportConfigTest] 서술(`.meta`)의 예외가 규칙 위 마지막 층이다 — 적은 칸만 바뀌고, `lods` 는 규칙의 단계를 통째로 바꾸며, 맞는 규칙이 없으면 기본 규칙이 바탕이다.
 */
SW_TEST_CASE( ModelImportConfigTest, MetaOverrideWinsOverRule )
{
    sw::editor::ModelImportConfig config;
    SW_REQUIRE_TRUE( config.load( R"({ "rules": [ {
        "name": "Kit", "filter": { "includePatterns": ["kit/**"] }, "importMaterials": false, "animationSampleRate": 24,
        "lods": [ { "triangleRatio": 0.5 } ]
    } ] })",
                                  sw::SerializeFormat::JSON ) );

    const sw::vector<sw::AssetImportOverride> listOverride = { makeOverride( "animationSampleRate", "60" ), makeOverride( "lods", R"([{"triangleRatio": 0.25}])" ),
                                                               makeOverride( "fracture", R"({"pieces": 20, "levels": [3]})" ) };
    const sw::editor::ModelImportRuleMatch    match        = config.resolveRule( "kit/skeleton_minion.glb", listOverride );
    SW_REQUIRE_FALSE( match.hasError() );
    SW_EXPECT_TRUE( match._bMatched );
    SW_EXPECT_EQUAL( 60.0f, match._rule._animationSampleRate );
    SW_EXPECT_TRUE( match._rule._bImportMaterials == SW_FALSE ); // 적지 않은 칸은 규칙 값
    SW_REQUIRE_EQUAL( size_t{ 1 }, match._rule._listLOD.size() );
    SW_EXPECT_EQUAL( 0.25f, match._rule._listLOD[0]._triangleRatio );
    SW_EXPECT_TRUE( match._rule._bFracture == SW_TRUE );
    SW_EXPECT_EQUAL( 20u, match._rule._fracture._pieceCount );
    // 해석한 규칙이 해시 글에 든다 — 예외를 고치면 그 에셋만 다시 임포트한다.
    SW_EXPECT_TRUE( match._rule.makeAnimationHashText() != config.findMatchingRule( "kit/skeleton_minion.glb" )._rule.makeAnimationHashText() );

    const sw::editor::ModelImportRuleMatch defaultMatch = config.resolveRule( "other/horse.glb", { makeOverride( "animationCodec", R"("raw")" ) } );
    SW_REQUIRE_FALSE( defaultMatch.hasError() );
    SW_EXPECT_FALSE( defaultMatch._bMatched );
    SW_EXPECT_EQUAL( sw::string( "raw" ), defaultMatch._rule._animationCodec );

    sw::editor::TextureImportConfig textureConfig;
    SW_REQUIRE_TRUE( textureConfig.load( R"({ "presets": { "Base": { "format": "BC7" } }, "rules": [ { "name": "All", "inherits": "Base" } ] })", sw::SerializeFormat::JSON ) );
    const sw::editor::TextureImportRuleMatch textureMatch = textureConfig.resolveRule( "raw/game/textures/blocks.png", { makeOverride( "format", R"("BC1")" ), makeOverride( "generateMips", "false" ) } );
    SW_REQUIRE_FALSE( textureMatch.hasError() );
    SW_EXPECT_TRUE( textureMatch._rule._format == sw::editor::TextureImportFormat::BC1 );
    SW_EXPECT_TRUE( textureMatch._rule._bGenerateMips == SW_FALSE );
}

/**
 * @brief [ModelImportConfigTest] 서술의 모르는 키 · 읽지 못하는 값 · 규칙을 고르는 칸 · JSON 값 하나가 아닌 글은 임포트 오류다(규칙만으로 임포트하지 않는다).
 */
SW_TEST_CASE( ModelImportConfigTest, UnknownOverrideKeyIsAnError )
{
    sw::editor::ModelImportConfig config;
    SW_REQUIRE_TRUE( config.load( R"({ "rules": [ { "name": "Kit", "filter": { "includePatterns": ["kit/**"] } } ] })", sw::SerializeFormat::JSON ) );

    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_TRUE( config.resolveRule( "kit/a.glb", { makeOverride( "animationCodek", R"("raw")" ) } ).hasError() );
    SW_EXPECT_LOG( "JSONFields.ValueOutOfRange" );
    SW_EXPECT_TRUE( config.resolveRule( "kit/a.glb", { makeOverride( "animationSampleRate", "0" ) } ).hasError() );
    SW_EXPECT_TRUE( config.resolveRule( "kit/a.glb", { makeOverride( "filter", R"({"includePatterns": ["*"]})" ) } ).hasError() );
    SW_EXPECT_TRUE( config.resolveRule( "kit/a.glb", { makeOverride( "animationSampleRate", R"(60, "name": "x")" ) } ).hasError() );
    SW_EXPECT_TRUE( config.resolveRule( "kit/a.glb", { makeOverride( "animationCodec", "raw" ) } ).hasError() ); // 글 값은 따옴표로 적는다
    SW_EXPECT_TRUE( config.resolveRule( "kit/a.glb", { makeOverride( "seed", "1" ), makeOverride( "seed", "2" ) } ).hasError() );
}

/**
 * @brief [ModelImportConfigTest] 와일드카드 없는 포함 패턴(한 파일 규칙)은 로드 오류다 — 한 파일 예외는 그 에셋의 서술에 든다.
 */
SW_TEST_CASE( ModelImportConfigTest, SingleFilePatternIsRejected )
{
    SW_EXPECT_LOG( "AssetImportConfig.SingleFilePattern" );
    sw::editor::ModelImportConfig config;
    SW_EXPECT_FALSE( config.load( R"({ "rules": [ { "name": "One", "filter": { "includePatterns": ["raw/common/models/kaykit/skeleton_minion.glb"] } } ] })", sw::SerializeFormat::JSON ) );
    SW_EXPECT_TRUE( config.getRules().empty() );
    SW_EXPECT_TRUE( config.load( R"({ "rules": [ { "name": "Kit", "filter": { "includePatterns": ["raw/common/models/kaykit/**"], "excludePatterns": ["*/skeleton_minion.glb"] } } ] })", sw::SerializeFormat::JSON ) );

    sw::editor::TextureImportConfig textureConfig;
    SW_EXPECT_FALSE( textureConfig.load( R"({ "rules": [ { "name": "One", "filter": { "includePatterns": ["raw/game/textures/blocks.png"] } } ] })", sw::SerializeFormat::JSON ) );
}

/**
 * @brief [ImportConfigReadTest] 텍스처 규칙을 고르는 글은 이름 · 조건이 바뀌면 바뀌고, 압축 설정만 바뀌면 그대로다
 */
SW_TEST_CASE( ImportConfigReadTest, SelectionTextFollowsNamesAndFilters )
{
    const auto makeText = []( sw::string_view rules )
    {
        sw::editor::TextureImportConfig config;
        SW_EXPECT_TRUE( config.load( rules, sw::SerializeFormat::JSON ) );
        return config.makeSelectionText();
    };
    const sw::string base = makeText( R"({ "rules": [ { "name": "Normal", "format": "BC5", "sRGB": false, "filter": { "includePatterns": ["*_n.*"] } } ] })" );
    SW_EXPECT_EQUAL( base, makeText( R"({ "rules": [ { "name": "Normal", "format": "BC7", "filter": { "includePatterns": ["*_n.*"] } } ] })" ) );
    SW_EXPECT_TRUE( base != makeText( R"({ "rules": [ { "name": "Normal2", "format": "BC5", "sRGB": false, "filter": { "includePatterns": ["*_n.*"] } } ] })" ) );
    SW_EXPECT_TRUE( base != makeText( R"({ "rules": [ { "name": "Normal", "format": "BC5", "sRGB": false, "filter": { "excludePatterns": ["*_n.*"] } } ] })" ) );
}

SW_TEST_FILE_END()
