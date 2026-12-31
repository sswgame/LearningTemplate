// 임포트 규칙 JSON 이 `PROPERTY` 스키마(`JSONFields`)로 읽히는지 본다 — 적은 키만 읽기(텍스처 쓰임 값 · 서술 예외), 모르는 키 · 값 · 범위 거절.
#include "pch.h"

#define SW_TEST_INTERNAL // 기동 설정(`EngineDefaultAssetsSubsystem`)을 엔진 범위에서 직접 읽는다

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Asset/AssetImportPathFilter.h"
#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestImportConfigRead )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct TextureImportConfigTestAccess @brief `TextureImportConfig` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextureImportConfigTestAccess
    {
        static constexpr const utf8* kLoad = "load";

        static bool load( TextureImportConfig& self, string_view text ) { return test::ReflectedMethod<bool( string_view )>::call( self, kLoad, text ); }
    };

    /** @struct ModelImportConfigTestAccess @brief `ModelImportConfig` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModelImportConfigTestAccess
    {
        static constexpr const utf8* kListRuleField = "_listRule";
        static constexpr const utf8* kLoad = "load";
        static constexpr const utf8* kFindMatchingRule = "findMatchingRule";

        static const vector<ModelImportRule>& getRules( const ModelImportConfig& self ) { return test::ReflectedFieldRead::readReference<vector<ModelImportRule>>( self, kListRuleField ); }
        static bool                           load( ModelImportConfig& self, string_view text ) { return test::ReflectedMethod<bool( string_view )>::call( self, kLoad, text ); }
        static ModelImportRuleMatch           findMatchingRule( const ModelImportConfig& self, string_view relativePath ) { return test::ReflectedMethod<ModelImportRuleMatch( string_view )>::call( self, kFindMatchingRule, relativePath ); }
    };

    sw::AssetImportOverride makeOverride( const char* pKey, const char* pValue )
    {
        sw::AssetImportOverride item;
        item._key   = pKey;
        item._value = pValue;
        return item;
    }

    /** @brief 모든 쓰임을 적은 텍스처 설정 글입니다. Color 항목만 @p colorEntry 로, @p extraEntry 는 맨 끝에 더한다(`"Name": { … }` 꼴, 앞 쉼표 없이). */
    sw::string makeTypesText( sw::string_view colorEntry, sw::string_view extraEntry = {} )
    {
        sw::StringBuilder<sw::constant::buffer::kMax1024> text;
        text.appendFormat( R"({ "types": { "Color": %#, "Normal": { "format": "BC5", "sRGB": false }, "ORM": { "format": "BC1", "sRGB": false },)"
                           R"( "Roughness": { "sRGB": false, "normalRoughnessChannel": "RGB" }, "HDR": { "format": "BC6H", "sRGB": false },)"
                           R"( "UI": { "format": "B8G8R8A8", "generateMips": false, "sRGB": false, "swizzle": "BGRA" }, "LUT": { "format": "R8G8B8A8", "generateMips": false, "sRGB": false },)"
                           R"( "PixelArt": { "format": "R8G8B8A8", "generateMips": false }, "Data": { "format": "R8G8B8A8", "sRGB": false }%#%# } })",
                           colorEntry, extraEntry.empty() ? "" : ", ", extraEntry );
        return text.toString();
    }

    /** @brief 임포트 규칙 칸 하나가 임포트 스탬프의 어디에 드는지 적은 줄입니다(리플렉션 칸 이름, 섞는 함수 또는 빼는 이유). */
    struct DigestFieldRow
    {
        const char* _pName;
        const char* _pWhere;
    };

    /** @brief @p type 의 칸 가운데 @p arrRow 에 없는 칸 이름입니다. 줄 수가 칸 수와 다르면 "<줄 수>" 이고, 모두 맞으면 빈 글입니다. */
    template <size_t kRowCount>
    sw::string findUnlistedDigestField( const sw::TypeInfo& type, const DigestFieldRow ( &arrRow )[kRowCount] )
    {
        const sw::PropertyListView listProperty = type.getProperties();
        for ( size_t index = 0; index < listProperty.size(); ++index )
        {
            const sw::string_view name    = listProperty[index]._name.view();
            bool                  bListed = false;
            for ( const DigestFieldRow& row : arrRow )
            {
                bListed = bListed || name == sw::string_view( row._pName );
            }
            if ( bListed == false )
                return sw::string( name );
        }
        return listProperty.size() == kRowCount ? sw::string{} : sw::string( "<줄 수>" );
    }
} // namespace

/**
 * @brief [ImportConfigReadTest] 쓰임마다 적은 키만 읽고(나머지는 기본값), 서술이 선언한 쓰임의 값 위에 서술 예외가 얹힌다.
 */
SW_TEST_CASE( ImportConfigReadTest, TextureTypeSettingsAndMetaOverrides )
{
    using sw::editor::TextureType;
    sw::editor::TextureImportConfig config;
    SW_REQUIRE_TRUE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC7" })" ) ) );
    const sw::editor::TextureImportRule& ui = config.getTypeRule( TextureType::UI );
    SW_EXPECT_TRUE( ui._type == TextureType::UI );
    SW_EXPECT_TRUE( ui._format == sw::editor::TextureImportFormat::B8G8R8A8 );
    SW_EXPECT_TRUE( ui._swizzle == sw::editor::TextureSwizzle::BGRA );
    SW_EXPECT_TRUE( ui._bGenerateMips == SW_FALSE );
    SW_EXPECT_TRUE( config.getTypeRule( TextureType::Roughness )._format == sw::editor::TextureImportFormat::BC7 ); // 적지 않은 칸은 기본값
    SW_EXPECT_TRUE( config.getTypeRule( TextureType::Roughness )._normalRoughnessChannel == sw::editor::TextureRoughnessChannel::RGB );

    const sw::editor::TextureImportRuleMatch normal = config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "type", R"("Normal")" ), makeOverride( "generateMips", "false" ),
                                                                                                          makeOverride( "normalRoughnessSource", R"("brick_n.png")" ) } );
    SW_REQUIRE_FALSE( normal.hasError() );
    SW_EXPECT_TRUE( normal._bMatched );
    SW_EXPECT_TRUE( normal._rule._type == TextureType::Normal );
    SW_EXPECT_TRUE( normal._rule._format == sw::editor::TextureImportFormat::BC5 );
    SW_EXPECT_TRUE( normal._rule._bSRGB == SW_FALSE );
    SW_EXPECT_TRUE( normal._rule._bGenerateMips == SW_FALSE );
    SW_EXPECT_EQUAL( sw::string( "brick_n.png" ), normal._rule._normalRoughnessSource );
}

/**
 * @brief [ImportConfigReadTest] 쓰임을 선언하지 않은 서술 · 모르는 쓰임은 임포트 오류다 — 파일 이름(`_normal`)으로 짐작하지 않고, 고를 수 있는 쓰임을 적는다.
 * @details 음성 대조: 이름 꼬리로 고르던 판에서는 `brick_normal.png` 가 선언 없이 노멀 규칙으로 읽혔다.
 */
SW_TEST_CASE( ImportConfigReadTest, TextureWithoutDeclaredTypeIsAnError )
{
    sw::editor::TextureImportConfig config;
    SW_REQUIRE_TRUE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC7" })" ) ) );
    const sw::editor::TextureImportRuleMatch missing = config.resolveRule( "raw/game/textures/brick_normal.png", {} );
    SW_EXPECT_TRUE( missing.hasError() );
    SW_EXPECT_FALSE( missing._bMatched );
    SW_EXPECT_TRUE( sw::StringUtil::contains( missing._error, "Normal" ) && sw::StringUtil::contains( missing._error, "PixelArt" ) ); // 고를 수 있는 쓰임을 모두 적는다
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick_normal.png", { makeOverride( "format", R"("BC5")" ) } ).hasError() );
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "type", R"("Normals")" ) } ).hasError() );
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "type", R"("normal")" ) } ).hasError() ); // 철자 그대로
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "type", "Normal" ) } ).hasError() );     // 글 값은 따옴표로 적는다
    SW_EXPECT_FALSE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "type", R"("Normal")" ) } ).hasError() );
}

/**
 * @brief [ImportConfigReadTest] 저장소의 텍스처 원본은 모두 `.meta` 에 쓰임을 선언했고, 저장소 설정으로 규칙이 풀린다(새 원본이 선언 없이 들어오면 여기서 진다)
 */
SW_TEST_CASE( ImportConfigReadTest, EveryCommittedTextureSourceDeclaresAType )
{
    sw::editor::TextureImportConfig config;
    SW_REQUIRE_TRUE( config.loadFromFile( sw::editor::TextureImporter::makeDefaultImportConfigPath() ) );
    sw::vector<sw::AbsolutePath> listFile;
    const sw::AbsolutePath&      contentRoot = sw::ProcessRoots::get()._content;
    for ( const sw::string& domain : sw::AssetPaths::collectContentDomains( contentRoot, { sw::ContentRootType::Source } ) )
    {
        sw::vector<sw::AbsolutePath> listDomainFile;
        SW_REQUIRE_TRUE( sw::FileUtil::collectFiles( sw::AssetPaths::joinContentPath( contentRoot, domain ), "", listDomainFile, sw::ScanDepth::Recursive ) );
        listFile.insert( listFile.end(), listDomainFile.begin(), listDomainFile.end() );
    }
    const sw::AssetIdentityRules& rules = sw::engine::EngineScopeUtil::getSubsystem<sw::EngineDefaultAssetsSubsystem>().getIdentityRules();
    uint32                        count{ 0 };
    for ( const sw::AbsolutePath& path : listFile )
    {
        const bool bTexture = sw::StringUtil::contains( path.str(), "/textures/" ) && sw::AssetImportRules{ rules }.isImportSource( sw::editor::TextureImporter::kImportFolder, path.str() );
        if ( bTexture == false )
            continue;
        ++count;
        sw::vector<sw::AssetImportOverride> listOverride;
        SW_REQUIRE_TRUE_MSG( sw::editor::AssetImportPathFilter::readMetaOverrides( path, listOverride ), path.c_str() );
        const sw::editor::TextureImportRuleMatch match = config.resolveRule( path.str(), listOverride );
        SW_EXPECT_TRUE_MSG( match.hasError() == false, match._error.c_str() );
    }
    SW_EXPECT_TRUE( count > 0 ); // 원본 폴더를 못 찾아 0 이면 아무것도 보지 않은 것이다
}

/**
 * @brief [ImportConfigReadTest] 설정은 모든 쓰임을 한 번씩 적는다 — 빠진 쓰임 · 모르는 쓰임 · 옛 규칙 키 · 쓰임 값의 곁 파일 칸은 로드 오류다.
 */
SW_TEST_CASE( ImportConfigReadTest, TextureTypeTableMustBeComplete )
{
    sw::editor::TextureImportConfig config;
    SW_EXPECT_LOG( "TextureImportConfig.TypeMissing" );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, R"({ "types": { "Color": { "format": "BC7" } } })" ) );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC7" })", R"("Albedo": { "format": "BC7" })" ) ) );
    SW_EXPECT_LOG( "JSONFields.UnknownField" );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, R"({ "types": {}, "rules": [] })" ) );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "normalRoughnessSource": "a_normal.png" })" ) ) );
}

/**
 * @brief [ImportConfigReadTest] 규칙 파일이 없으면 기본 규칙으로 넘어가지 않고 오류다 — 에디터 핫 리로드와 헤드리스 임포트가 같은 답을 받는다.
 */
SW_TEST_CASE( ImportConfigReadTest, MissingRuleFilesAreErrors )
{
    const sw::AbsolutePath missing = sw::test::TestRunner::makeScratchPath( "NoImportConfig.json" );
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
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "generate_mips": false })" ) ) );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "filter": { "includePatterns": ["*"] } })" ) ) ); // 경로 조건은 칸이 아니다
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC2" })" ) ) );
    SW_EXPECT_LOG( "JSONFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, "{}" ) );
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
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC5" })" ) ) ); // sRGB 기본값은 true
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC4", "sRGB": true })" ) ) );

    SW_REQUIRE_TRUE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC7" })" ) ) );
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick_n.png", { makeOverride( "type", R"("Normal")" ), makeOverride( "sRGB", "true" ) } ).hasError() );
    SW_EXPECT_TRUE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "type", R"("Color")" ), makeOverride( "format", R"("BC6H")" ) } ).hasError() );
    SW_EXPECT_FALSE( config.resolveRule( "raw/game/textures/brick.png", { makeOverride( "type", R"("Color")" ), makeOverride( "format", R"("BC1")" ) } ).hasError() );
}

/**
 * @brief [ImportConfigReadTest] 틀린 규칙 파일로 다시 읽으면 false 이고 쓰던 쓰임 값이 그대로다(핫 리로드가 반쯤 읽은 표로 임포트하지 않는다).
 */
SW_TEST_CASE( ImportConfigReadTest, FailedReloadKeepsThePreviousRules )
{
    using sw::editor::TextureType;
    sw::editor::TextureImportConfig config;
    SW_REQUIRE_TRUE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC7" })" ) ) );
    // 앞 쓰임(Color)은 읽힌 뒤 뒤 항목에서 진다 — 반쯤 읽은 새 값이 남지 않아야 한다.
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_FALSE( TextureImportConfigTestAccess::load( config, makeTypesText( R"({ "format": "BC1" })", R"("Zzz": {})" ) ) );
    SW_EXPECT_TRUE( config.getTypeRule( TextureType::Color )._format == sw::editor::TextureImportFormat::BC7 );
    SW_EXPECT_TRUE( config.getTypeRule( TextureType::Normal )._format == sw::editor::TextureImportFormat::BC5 );
}

/**
 * @brief [ImportConfigReadTest] 모델 규칙은 이름을 지정한 칸 · 고정 배열 · 벡터 글 · 안쪽 파쇄 설정을 읽고, 적은 파쇄만 값이 있다.
 */
SW_TEST_CASE( ImportConfigReadTest, ModelRuleReadsNamedArrayAndNestedProperties )
{
    sw::editor::ModelImportConfig config;
    SW_REQUIRE_TRUE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ {
        "name": "A",
        "translation": [-2.0, 0.0, -1.5],
        "clips": ["Idle", "Run"],
        "importMaterials": false,
        "recenter": "BottomCenter",
        "fracture": { "pattern": "Slices", "volume": "Bounds", "pieces": 24, "levels": [4, 8], "slices": [2, 3, 4], "interiorColor": "0.5, 0.25, 0.75, 1", "impactPoint": "1, 2, 3" },
        "lods": [ { "triangleRatio": 0.5 }, { "triangleRatio": 0.25, "maxError": 0.05 } ]
    } ] })" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, ModelImportConfigTestAccess::getRules( config ).size() );
    const sw::editor::ModelImportRule& rule = ModelImportConfigTestAccess::getRules( config )[0];
    SW_EXPECT_NEAR( -2.0f, rule._arrTranslation[0], 1e-6 );
    SW_EXPECT_NEAR( -1.5f, rule._arrTranslation[2], 1e-6 );
    SW_EXPECT_EQUAL( size_t{ 2 }, rule._listClipName.size() );
    SW_EXPECT_TRUE( rule._bImportMaterials == SW_FALSE );
    SW_EXPECT_TRUE( rule._bImportAnimations == SW_TRUE );
    SW_EXPECT_TRUE( rule._recenter == sw::editor::ModelRecenter::BottomCenter );
    SW_EXPECT_FALSE( rule._impostor.has_value() );
    SW_REQUIRE_TRUE( rule._fracture.has_value() );
    SW_EXPECT_TRUE( rule._fracture->_pattern == sw::FracturePattern::Slices );
    SW_EXPECT_TRUE( rule._fracture->_volume == sw::FractureVolume::Bounds );
    SW_EXPECT_EQUAL( 24u, rule._fracture->_pieceCount );
    SW_EXPECT_EQUAL( size_t{ 2 }, rule._fracture->_listLevelCount.size() );
    SW_EXPECT_EQUAL( 3u, rule._fracture->_arrSliceCount[1] );
    SW_EXPECT_NEAR( 0.25f, rule._fracture->_interiorColor._g, 1e-6 );
    SW_EXPECT_NEAR( 3.0f, rule._fracture->_impactPoint._z, 1e-6 );
    SW_EXPECT_NEAR( 0.15f, rule._fracture->_sliceJitter, 1e-6 ); // 적지 않은 칸은 초기값이다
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
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "animationSampleRate": 0 } ] })" ) );
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "animationSampleRate": 3000 } ] })" ) ); // 30 의 자릿수 오타 — 상한(240) 밖
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "fracture": { "levels": [0] } } ] })" ) );
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "fracture": { "sliceJitter": 0.9 } } ] })" ) );
    SW_EXPECT_LOG( "JSONFields.ValueUnreadable" );
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "translation": [1, 2] } ] })" ) );
    SW_EXPECT_LOG( "ModelImportConfig.ModelImportConfigRuleUnknownAnimation" );
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "animationCodec": "nope" } ] })" ) );
    SW_EXPECT_LOG( "ModelImportConfig.KeyFrameStripNeedsACL" ); // raw 는 키프레임을 빼지 않는다
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "animationCodec": "raw", "animationKeyFrameStripThreshold": 0.001 } ] })" ) );
    SW_EXPECT_TRUE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "animationCodec": "acl", "animationKeyFrameStripThreshold": 0.001 } ] })" ) );
    SW_EXPECT_LOG( "ModelImportConfig.EntryNeedsNumbersTriangle" );
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "lods": [ { "triangleRatio": 0.2 }, { "triangleRatio": 0.4 } ] } ] })" ) );
    SW_EXPECT_TRUE( ModelImportConfigTestAccess::getRules( config ).empty() );
}

/**
 * @brief [ModelImportConfigTest] 서술(`.meta`)의 예외가 규칙 위 마지막 층이다 — 적은 칸만 바뀌고, `lods` 는 규칙의 단계를 통째로 바꾸며, 맞는 규칙이 없으면 기본 규칙이 바탕이다.
 */
SW_TEST_CASE( ModelImportConfigTest, MetaOverrideWinsOverRule )
{
    sw::editor::ModelImportConfig config;
    SW_REQUIRE_TRUE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ {
        "name": "Kit", "filter": { "includePatterns": ["kit/**"] }, "importMaterials": false, "animationSampleRate": 24,
        "lods": [ { "triangleRatio": 0.5 } ]
    } ] })" ) );

    const sw::vector<sw::AssetImportOverride> listOverride = { makeOverride( "animationSampleRate", "60" ), makeOverride( "lods", R"([{"triangleRatio": 0.25}])" ),
                                                               makeOverride( "fracture", R"({"pieces": 20, "levels": [3]})" ) };
    const sw::editor::ModelImportRuleMatch    match        = config.resolveRule( "kit/skeleton_minion.glb", listOverride );
    SW_REQUIRE_FALSE( match.hasError() );
    SW_EXPECT_TRUE( match._bMatched );
    SW_EXPECT_EQUAL( 60.0f, match._rule._animationSampleRate );
    SW_EXPECT_TRUE( match._rule._bImportMaterials == SW_FALSE ); // 적지 않은 칸은 규칙 값
    SW_REQUIRE_EQUAL( size_t{ 1 }, match._rule._listLOD.size() );
    SW_EXPECT_EQUAL( 0.25f, match._rule._listLOD[0]._triangleRatio );
    SW_REQUIRE_TRUE( match._rule._fracture.has_value() );
    SW_EXPECT_EQUAL( 20u, match._rule._fracture->_pieceCount );
    SW_EXPECT_FALSE( match._rule._impostor.has_value() );
    // 해석한 규칙이 해시 글에 든다 — 예외를 고치면 그 에셋만 다시 임포트한다.
    SW_EXPECT_TRUE( match._rule.makeAnimationHashText() != ModelImportConfigTestAccess::findMatchingRule( config, "kit/skeleton_minion.glb" )._rule.makeAnimationHashText() );

    const sw::editor::ModelImportRuleMatch defaultMatch = config.resolveRule( "other/horse.glb", { makeOverride( "animationCodec", R"("raw")" ) } );
    SW_REQUIRE_FALSE( defaultMatch.hasError() );
    SW_EXPECT_FALSE( defaultMatch._bMatched );
    SW_EXPECT_EQUAL( sw::string( "raw" ), defaultMatch._rule._animationCodec );

    sw::editor::TextureImportConfig textureConfig;
    SW_REQUIRE_TRUE( TextureImportConfigTestAccess::load( textureConfig, makeTypesText( R"({ "format": "BC7" })" ) ) );
    const sw::editor::TextureImportRuleMatch textureMatch =
        textureConfig.resolveRule( "raw/game/textures/blocks.png", { makeOverride( "type", R"("Color")" ), makeOverride( "format", R"("BC1")" ), makeOverride( "generateMips", "false" ) } );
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
    SW_REQUIRE_TRUE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "name": "Kit", "filter": { "includePatterns": ["kit/**"] } } ] })" ) );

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
 * @brief [ModelImportConfigTest] 해시 글의 클립 이름 목록이 원소 경계를 지키는지 검증 — 쉼표가 든 클립 하나(`a,b`)와 클립 둘(`a` · `b`)이 같은 해시 글이면 규칙을 바꿔도 다시 임포트하지 않는다.
 */
SW_TEST_CASE( ModelImportConfigTest, ClipNamesKeepTheirBoundariesInTheHashText )
{
    sw::editor::ModelImportRule joined{};
    joined._listClipName = sw::vector<sw::string>{ "a,b" };
    sw::editor::ModelImportRule split{};
    split._listClipName = sw::vector<sw::string>{ "a", "b" };
    SW_EXPECT_TRUE( joined.makeAnimationHashText() != split.makeAnimationHashText() );

    // 이웃 칸과의 경계도 같다: 클립 이름에 든 `;body=` 가 몸 메시 칸으로 읽히면 두 규칙의 글이 같아진다.
    sw::editor::ModelImportRule clipWithSeparator{};
    clipWithSeparator._listClipName = sw::vector<sw::string>{ "x,;body=y" };
    sw::editor::ModelImportRule clipAndBody{};
    clipAndBody._listClipName = sw::vector<sw::string>{ "x" };
    clipAndBody._bodySurface  = "y,;body=";
    SW_EXPECT_TRUE( clipWithSeparator.makeAnimationHashText() != clipAndBody.makeAnimationHashText() );
}

/**
 * @brief [ModelImportConfigTest] 와일드카드 없는 포함 패턴(한 파일 규칙)은 로드 오류다 — 한 파일 예외는 그 에셋의 서술에 든다.
 */
SW_TEST_CASE( ModelImportConfigTest, SingleFilePatternIsRejected )
{
    SW_EXPECT_LOG( "AssetImportConfig.SingleFilePattern" );
    sw::editor::ModelImportConfig config;
    SW_EXPECT_FALSE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "name": "One", "filter": { "includePatterns": ["raw/common/models/kaykit/skeleton/skeleton_minion.glb"] } } ] })" ) );
    SW_EXPECT_TRUE( ModelImportConfigTestAccess::getRules( config ).empty() );
    SW_EXPECT_TRUE( ModelImportConfigTestAccess::load( config, R"({ "rules": [ { "name": "Kit", "filter": { "includePatterns": ["raw/common/models/kaykit/**"], "excludePatterns": ["*/skeleton_minion.glb"] } } ] })" ) );
}

/**
 * @brief [ImportConfigReadTest] 모델 · 텍스처 임포트 규칙의 리플렉션 칸이 모두 임포트 스탬프에 들거나 빼는 이유가 적혀 있다.
 * @details 스탬프 글은 손으로 칸을 나열한다(끈 기본값은 섞지 않아 옛 스탬프가 맞고, 단계를 쓰지 않는 모델은 굽기 단계 글이 비고, 텍스처는 해석한 형식을 섞는다).
 *          칸을 더하고 스탬프 함수를 고치지 않으면 규칙을 바꿔도 다시 임포트하지 않는데, 컴파일은 잡지 못한다. 이 표에 없는 칸이 생기면 여기서 진다.
 */
SW_TEST_CASE( ImportConfigReadTest, EveryRuleFieldIsInTheImportDigest )
{
    constexpr const char* kAnimation = "ModelImportRule::makeAnimationHashText";
    constexpr const char* kSource    = "ModelImporter::computeSourceHash";
    constexpr const char* kSelect    = "규칙을 고르는 칸 — 결과를 바꾸지 않는다";
    constexpr DigestFieldRow kArrModel[] = {
        { "_name", kSelect }, { "_filter", kSelect }, { "_fracture", "ModelImportRule::makeFractureHashText" }, { "_impostor", "ModelImportRule::makeImpostorHashText" },
        { "lods", "ModelImportRule::makeLODHashText" }, { "translation", kSource }, { "_recenter", kSource }, { "clips", kAnimation }, { "_animationCodec", kAnimation },
        { "_rootMotionBone", kAnimation }, { "_animationSampleRate", kAnimation }, { "_animationPrecision", kAnimation }, { "_animationShellDistance", kAnimation },
        { "_bodySurface", kAnimation }, { "_bodySurfaceDistance", kAnimation }, { "_bImportAnimations", kAnimation }, { "_bImportAttachments", kAnimation },
        { "_bImportMaterials", kAnimation }, { "_bPartialSkeleton", kAnimation }, { "_bMeshCollision", kAnimation }, { "_animationKeyFrameStripThreshold", kAnimation },
        { "_animationCurveTolerance", kAnimation },
    };
    constexpr const char*   kFracture      = "ModelImportRule::makeFractureHashText";
    constexpr DigestFieldRow kArrFracture[] = {
        { "levels", kFracture }, { "_interiorColor", kFracture }, { "_impactPoint", kFracture }, { "_clusterRadius", kFracture }, { "_clusterFraction", kFracture },
        { "_interiorUvScale", kFracture }, { "_sliceJitter", kFracture }, { "_seed", kFracture }, { "pieces", kFracture }, { "slices", kFracture },
        { "maxHullPoints", kFracture }, { "_pattern", kFracture }, { "_volume", kFracture },
    };
    constexpr DigestFieldRow kArrImpostor[] = { { "_framesPerAxis", "ModelImportRule::makeImpostorHashText" }, { "_frameResolution", "ModelImportRule::makeImpostorHashText" } };
    constexpr DigestFieldRow kArrLOD[]      = { { "_triangleRatio", "ModelImportRule::makeLODHashText" }, { "_maxError", "ModelImportRule::makeLODHashText" } };
    constexpr const char*   kTextureRule   = "TextureImporter::makeRuleText";
    constexpr const char*   kTextureSource = "TextureImporter::computeSourceHash";
    constexpr DigestFieldRow kArrTexture[]  = {
        { "_format", kTextureRule }, { "_swizzle", kTextureRule }, { "_bGenerateMips", kTextureRule }, { "_bSRGB", kTextureRule }, { "_bInvertGreen", kTextureRule },
        { "_bQuickCompress", kTextureRule }, { "_bPreserveMipCoverage", kTextureRule }, { "_bDilateColor", kTextureRule }, { "_mipCoverageAlphaRef", kTextureRule },
        { "_normalRoughnessChannel", kTextureSource }, { "type", "쓰임은 값을 고를 뿐이고 해석한 칸이 든다" }, { "channelSources", kTextureSource },
        { "normalRoughnessSource", kTextureSource },
    };
    SW_EXPECT_EQUAL( sw::string{}, findUnlistedDigestField( *sw::editor::ModelImportRule::StaticType(), kArrModel ) );
    SW_EXPECT_EQUAL( sw::string{}, findUnlistedDigestField( *sw::FractureSettings::StaticType(), kArrFracture ) );
    SW_EXPECT_EQUAL( sw::string{}, findUnlistedDigestField( *sw::editor::ModelImportImpostorRule::StaticType(), kArrImpostor ) );
    SW_EXPECT_EQUAL( sw::string{}, findUnlistedDigestField( *sw::editor::ModelImportLODRule::StaticType(), kArrLOD ) );
    SW_EXPECT_EQUAL( sw::string{}, findUnlistedDigestField( *sw::editor::TextureImportRule::StaticType(), kArrTexture ) );
}

/** @brief [ImportConfigReadTest] 모델 · 텍스처 임포트 규칙의 모든 칸은 읽고 쓰고 다시 읽어도 키 · 값이 같다 */
SW_TEST_CASE( ImportConfigReadTest, RulesSurviveRewrite )
{
    sw::FormatRoundTripTestUtil::expectJSONSurvivesRewrite(
        "sw::editor::ModelImportConfigFile",
        R"({ "rules": [ { "name": "r", "filter": { "includePatterns": [ "a/**" ], "excludePatterns": [ "b/**" ], "includePaths": [ "c" ], "excludePaths": [ "d" ] },)"
        R"( "fracture": { "levels": [ 3, 9 ], "interiorColor": "0.5,0.25,0.75,1", "impactPoint": "0.5,1.5,2.5", "clusterRadius": 0.25, "clusterFraction": 0.25, "interiorUvScale": 0.5,)"
        R"( "sliceJitter": 0.25, "seed": 7, "pieces": 20, "slices": [ 2, 3, 4 ], "maxHullPoints": 32, "pattern": "Slices", "volume": "Hull" },)"
        R"( "impostor": { "framesPerAxis": 8, "frameResolution": 64 }, "lods": [ { "triangleRatio": 0.25, "maxError": 0.5 } ], "translation": [ 0.5, 1.5, -2.5 ], "clips": [ "run", "walk" ],)"
        R"( "animationCodec": "raw", "rootMotionBone": "root", "animationSampleRate": 60.5, "animationPrecision": 0.25, "animationShellDistance": 0.5, "animationKeyFrameStripThreshold": 0.25,)"
        R"( "animationCurveTolerance": 0.125, "bodySurface": "game/body.mesh", "bodySurfaceDistance": 0.25, "recenter": "BottomCenter", "importAnimations": false, "importAttachments": false,)"
        R"( "importMaterials": false, "partialSkeleton": true, "meshCollision": true } ] })" );
    sw::FormatRoundTripTestUtil::expectJSONSurvivesRewrite(
        "sw::editor::TextureImportConfigFile",
        R"({ "types": { "Normal": { "format": "BC5", "swizzle": "BGRA", "generateMips": false, "sRGB": false, "invertGreen": true, "quickCompress": true, "preserveMipCoverage": true,)"
        R"( "dilateColor": true, "mipCoverageAlphaRef": 0.25, "normalRoughnessChannel": "RGB" } } })" );
    sw::FormatRoundTripTestUtil::expectJSONSurvivesRewrite(
        "sw::editor::TextureImportRule",
        R"({ "format": "BC1", "swizzle": "RGB1", "generateMips": false, "sRGB": false, "invertGreen": true, "quickCompress": true, "preserveMipCoverage": true, "dilateColor": true,)"
        R"( "mipCoverageAlphaRef": 0.25, "normalRoughnessChannel": "RGB", "type": "ORM", "channelSources": [ "ao.png", "rough.png" ], "normalRoughnessSource": "normal.png" })" );
}

SW_TEST_FILE_END()
