// ModelImportMaterial — 일반 glTF 의 금속도 · 거칠기 머티리얼 읽기: 바깥 이미지 경로(`../`) · 파일 이름 접미사 · factor · 가림(ORM 에 묶였을 때만).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/ModelImport/ModelImportGeometry.h"
#include "Editor/Common/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Common/Asset/ModelImport/ModelImportUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"

SW_TEST_FILE_BEGIN( TestModelImportPBR )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief cgltf 로 읽은 glTF 입니다(버퍼 없이 JSON 만). */
    struct ParsedGltf
    {
        cgltf_data* _pData = nullptr;
        ~ParsedGltf() { cgltf_free( _pData ); }
    };

    /**
     * @brief 내려받은 스캔 에셋처럼 이미지를 원본 옆이 아닌 텍스처 원본 폴더(`Content_Raw/textures/`)에 두고 `../` 로 가리키는 glTF 를 만들어 읽습니다.
     * @param bOcclusionInORM true 면 가림 텍스처가 ORM 과 같은 이미지다(glTF 의 ORM 묶음), false 면 가림이 없다(Poly Haven).
     */
    bool parseScanLikeGltf( const AbsolutePath& root, bool bOcclusionInORM, ParsedGltf& outParsed, AbsolutePath& outSourcePath )
    {
        const AbsolutePath textureFolder = root.join( "Content_Raw/textures/scan" );
        if ( FileUtil::ensureFolderExists( textureFolder ).has_value() == false || FileUtil::ensureFolderExists( root.join( "Content_Raw/models" ) ).has_value() == false )
            return false;
        for ( const utf8* pName : { "crate_diff_2k.jpg", "crate_nor_gl_2k.jpg", "crate_arm_2k.jpg" } )
        {
            if ( FileUtil::writeFile( textureFolder.join( pName ), pName ).has_value() == false )
                return false;
        }
        const string                              occlusion = bOcclusionInORM ? R"(, "occlusionTexture": { "index": 2, "strength": 0.5 })" : "";
        StringBuilder<constant::buffer::kMax2048> json;
        json.appendFormat( R"({ "asset": { "version": "2.0" },
            "images": [ { "uri": "../textures/scan/crate_diff_2k.jpg", "mimeType": "image/jpeg" },
                        { "uri": "../textures/scan/crate_nor_gl_2k.jpg", "mimeType": "image/jpeg" },
                        { "uri": "../textures/scan/crate_arm_2k.jpg", "mimeType": "image/jpeg" } ],
            "textures": [ { "source": 0 }, { "source": 1 }, { "source": 2 } ],
            "materials": [ { "name": "Untextured" },
                           { "name": "Wooden Crate", "normalTexture": { "index": 1, "scale": 0.75 },
                             "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 }, "metallicRoughnessTexture": { "index": 2 },
                                                       "baseColorFactor": [ 1, 0.5, 0.25, 1 ], "metallicFactor": 0.2, "roughnessFactor": 0.9 }%# } ] })",
                           occlusion );
        outSourcePath = root.join( "Content_Raw/models/crate.gltf" );
        cgltf_options params{};
        return cgltf_parse( &params, json.c_str(), json.size(), &outParsed._pData ) == cgltf_result_success;
    }
} // namespace

/**
 * @brief [ModelImportPBRTest] 첫 텍스처 머티리얼을 읽는다 — `../` 를 푼 이미지 원본 경로 · 바이트 · `_albedo` · `_normal` · `_orm` 접미사 · factor 그대로, 가림 없음은 0
 * @details 원본 경로에 `..` 가 남으면 머티리얼 쓰기가 "이미 텍스처 원본 폴더의 파일" 을 알아보지 못해 이미지를 한 벌 더 꺼낸다.
 */
SW_TEST_CASE( ModelImportPBRTest, ReadsFirstTexturedMaterialWithResolvedImagePaths )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportPbr" );
    ParsedGltf         parsed;
    AbsolutePath       sourcePath;
    SW_REQUIRE_TRUE( parseScanLikeGltf( root, false, parsed, sourcePath ) );

    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImportMaterial::readPBRMaterial( *parsed._pData, sourcePath, result ) );
    const ModelImportPBRMaterial& pbr = result._pbrMaterial;
    SW_REQUIRE_TRUE( pbr._bPresent == SW_TRUE );
    SW_EXPECT_EQUAL( string( "wooden_crate" ), pbr._name );
    SW_EXPECT_EQUAL( string( "wooden_crate_albedo" ), pbr._albedo._fileStem );
    SW_EXPECT_EQUAL( string( "wooden_crate_normal" ), pbr._normal._fileStem );
    SW_EXPECT_EQUAL( string( "wooden_crate_orm" ), pbr._orm._fileStem );
    SW_EXPECT_TRUE( pbr._albedo._sourcePath.find( ".." ) == string::npos );
    SW_EXPECT_TRUE( StringUtil::endsWith( pbr._albedo._sourcePath, "/Content_Raw/textures/scan/crate_diff_2k.jpg" ) );
    SW_EXPECT_EQUAL( string( ".jpg" ), pbr._orm._extension );
    const string expectedBytes = "crate_arm_2k.jpg";
    SW_EXPECT_TRUE( pbr._orm._bytes == vector<uint8>( expectedBytes.begin(), expectedBytes.end() ) );
    SW_EXPECT_NEAR( 0.5f, pbr._baseColor._y, 1e-6f );
    SW_EXPECT_NEAR( 0.2f, pbr._metallic, 1e-6f );
    SW_EXPECT_NEAR( 0.9f, pbr._roughness, 1e-6f );
    SW_EXPECT_NEAR( 0.75f, pbr._normalScale, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, pbr._occlusionStrength, 1e-6f );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ModelImportPBRTest] 가림 텍스처가 ORM 과 같은 이미지면 그 strength 를 가림 세기로 쓴다
 */
SW_TEST_CASE( ModelImportPBRTest, OcclusionPackedInORMKeepsStrength )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportPbrAO" );
    ParsedGltf         parsed;
    AbsolutePath       sourcePath;
    SW_REQUIRE_TRUE( parseScanLikeGltf( root, true, parsed, sourcePath ) );

    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImportMaterial::readPBRMaterial( *parsed._pData, sourcePath, result ) );
    SW_EXPECT_NEAR( 0.5f, result._pbrMaterial._occlusionStrength, 1e-6f );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ModelImportPBRTest] 본문에 든 이미지(`data:` URI)와 퍼센트 표기 파일 이름을 읽는다 — 흰 텍스처로 넘어가거나 "파일 없음" 이 되지 않는다
 */
SW_TEST_CASE( ModelImportPBRTest, ReadsEmbeddedAndPercentEncodedImages )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportPbrURI" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "Content_Raw/models" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content_Raw/models/my tex.png" ), "png" ).has_value() );
    const string_view  json       = R"({ "asset": { "version": "2.0" },
        "images": [ { "uri": "data:image/jpeg;base64,YWJj" }, { "uri": "my%20tex.png" } ],
        "textures": [ { "source": 0 }, { "source": 1 } ],
        "materials": [ { "name": "Embedded", "normalTexture": { "index": 1 }, "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } } ] })";
    const AbsolutePath sourcePath = root.join( "Content_Raw/models/embedded.gltf" );
    ParsedGltf         parsed;
    cgltf_options      params{};
    SW_REQUIRE_TRUE( cgltf_parse( &params, json.data(), json.size(), &parsed._pData ) == cgltf_result_success );

    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImportMaterial::readPBRMaterial( *parsed._pData, sourcePath, result ) );
    SW_EXPECT_TRUE( result._pbrMaterial._albedo._bytes == ( vector<uint8>{ 'a', 'b', 'c' } ) );
    SW_EXPECT_EQUAL( string( ".jpg" ), result._pbrMaterial._albedo._extension );
    SW_EXPECT_TRUE( result._pbrMaterial._normal._bytes == ( vector<uint8>{ 'p', 'n', 'g' } ) );
    SW_EXPECT_TRUE( StringUtil::endsWith( result._pbrMaterial._normal._sourcePath, "/Content_Raw/models/my tex.png" ) );
}

/**
 * @brief [ModelImportPBRTest] 원본 해시는 옆에 둔 이미지의 내용을 따르고, 텍스처 원본 폴더의 이미지는 섞지 않는다(그 내용은 텍스처 임포트가 따라간다)
 * @details 섞은 이미지만 입력 기록에 오른다 — 감시 임포트의 역참조(`AssetImportInputIndex`)가 그 이미지만 바뀌어도 이 모델을 다시 대조한다.
 */
SW_TEST_CASE( ModelImportPBRTest, SourceHashFollowsExternalImages )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportPbrHash" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( root.join( "Content_Raw/models" ) ).has_value() && FileUtil::ensureFolderExists( root.join( "Content_Raw/textures" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content_Raw/models/side tex.png" ), "one" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content_Raw/textures/shared.png" ), "one" ).has_value() );
    const string_view    json = R"({ "asset": { "version": "2.0" }, "images": [ { "uri": "side%20tex.png" }, { "uri": "../textures/shared.png" } ] })";
    const vector<uint8>  bytes( json.begin(), json.end() );
    const AbsolutePath   sourcePath = root.join( "Content_Raw/models/side.gltf" );
    vector<AbsolutePath> listInput;
    const uint64         before = ModelImportUtil::mixExternalFiles( sourcePath, bytes, "rules", 1, listInput );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listInput.size() );
    SW_EXPECT_TRUE( PathText::getFileNamePart( listInput[0].str() ) == "side tex.png" );

    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content_Raw/textures/shared.png" ), "two" ).has_value() );
    SW_EXPECT_EQUAL( before, ModelImportUtil::mixExternalFiles( sourcePath, bytes, "rules", 1, listInput ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( "Content_Raw/models/side tex.png" ), "two" ).has_value() );
    SW_EXPECT_TRUE( before != ModelImportUtil::mixExternalFiles( sourcePath, bytes, "rules", 1, listInput ) );
}

/**
 * @brief [ModelImportPBRTest] 이미지를 꺼내는 모델의 원본 해시는 텍스처 규칙을 고르는 글을 따르고, 꺼내지 않는 모델(텍스처 원본 폴더를 가리킴 · 이미지 없음)은 따르지 않는다
 */
SW_TEST_CASE( ModelImportPBRTest, SourceHashFollowsImageRules )
{
    const AbsolutePath sourcePath = test::makeScratchPath( "ModelImportPbrRules" ).join( "Content_Raw/models/a.gltf" );
    const auto         mix        = [&sourcePath]( string_view json, string_view ruleText )
    {
        vector<AbsolutePath> listInput;
        return ModelImportUtil::mixExternalFiles( sourcePath, vector<uint8>( json.begin(), json.end() ), ruleText, 1, listInput );
    };
    constexpr string_view kEmbedded = R"({ "asset": { "version": "2.0" }, "images": [ { "uri": "data:image/png;base64,AA==" } ] })";
    constexpr string_view kRawOnly  = R"({ "asset": { "version": "2.0" }, "images": [ { "uri": "../textures/shared.png" } ] })";
    constexpr string_view kNoImage  = R"({ "asset": { "version": "2.0" } })";
    SW_EXPECT_TRUE( mix( kEmbedded, "a" ) != mix( kEmbedded, "b" ) );
    SW_EXPECT_EQUAL( mix( kRawOnly, "a" ), mix( kRawOnly, "b" ) );
    SW_EXPECT_EQUAL( mix( kNoImage, "a" ), mix( kNoImage, "b" ) );
}

/**
 * @brief [ModelImportPBRTest] glTF 가 가리키는 이미지 파일이 없으면 흰 텍스처로 넘어가지 않고 실패한다
 */
SW_TEST_CASE( ModelImportPBRTest, MissingImageFileFails )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportPbrMissing" );
    ParsedGltf         parsed;
    AbsolutePath       sourcePath;
    SW_REQUIRE_TRUE( parseScanLikeGltf( root, false, parsed, sourcePath ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( root.join( "Content_Raw/textures/scan/crate_nor_gl_2k.jpg" ) ).has_value() );

    ModelImportResult result;
    SW_EXPECT_LOG( "ModelImport.ImageFileMissing" );
    SW_EXPECT_FALSE( ModelImportMaterial::readPBRMaterial( *parsed._pData, sourcePath, result ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ModelImportPBRTest] glTF 입구(`ModelImportGeometry::parseDocument`)는 JSON 토큰이 문서 상한을 넘으면 cgltf 가 토큰 표를 잡기 전에 거절하고, 상한 안의 같은 꼴은 읽는다
 */
SW_TEST_CASE( ModelImportPBRTest, OversizedGltfJSONIsRefused )
{
    // extras 배열의 원소 하나가 토큰 하나다. 앞뒤 토큰(루트 · asset · version · extras 키 · 배열)은 열 개 안이다.
    const auto makeJSON = []( uint64 elementCount )
    {
        string json = R"({ "asset": { "version": "2.0" }, "extras": [)";
        for ( uint64 index = 0; index < elementCount; ++index )
        {
            json += index == 0 ? "0" : ",0";
        }
        json += "] }";
        return vector<uint8>( json.begin(), json.end() );
    };
    const cgltf_options params = ModelImportUtil::makeParams();
    ParsedGltf          small;
    SW_EXPECT_TRUE( ModelImportGeometry::parseDocument( params, makeJSON( 16 ), "small.gltf", small._pData ) == cgltf_result_success );

    ParsedGltf large;
    SW_EXPECT_LOG( "ModelImportGeometry.GlTFTooLarge" );
    SW_EXPECT_TRUE( ModelImportGeometry::parseDocument( params, makeJSON( ReadLimits::kMaxDocumentNodeCount ), "large.gltf", large._pData ) == cgltf_result_out_of_memory );
    SW_EXPECT_TRUE( large._pData == nullptr );
}

SW_TEST_FILE_END()
