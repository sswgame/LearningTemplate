// ModelImporter — 머티리얼이 여럿인 일반 glTF: 텍스처 머티리얼이 있으면 머티리얼마다 구간 + PBR 머티리얼, 텍스처 없는 머티리얼만이면 색을 구운 메시 하나.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Common/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Common/Asset/ModelImport/ModelImportVrm.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/ModelImport/ToonMaterialDef.h"
#include "Editor/Common/Asset/Texture/RawImageData.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Common/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestModelImportSections )

using namespace sw;
using namespace sw::editor;

namespace
{
    /**
     * @brief 삼각형 둘(프리미티브마다 하나, 머티리얼 0 · 1)인 glTF 를 원본 트리 @p sourceRoot 의 `models/pair.gltf` 에 씁니다(바깥 `.bin`, 기본색 이미지는 `textures/pair/`).
     * @param bTextured true 면 머티리얼 0 이 기본색 텍스처를 가진다.
     */
    bool writeTwoMaterialGltf( const AbsolutePath& sourceRoot, bool bTextured, AbsolutePath& outSourcePath )
    {
        const AbsolutePath modelFolder   = sourceRoot.join( "models" );
        const AbsolutePath textureFolder = sourceRoot.join( "textures/pair" );
        if ( FileUtil::ensureFolderExists( modelFolder ).has_value() == false || FileUtil::ensureFolderExists( textureFolder ).has_value() == false )
            return false;
        if ( FileUtil::writeFile( textureFolder.join( "wood.png" ), "wood" ).has_value() == false )
            return false;
        // 위치 6 개(삼각형 둘) — 바닥면의 두 삼각형이다.
        const float32 arrPosition[18]{ 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 1 };
        if ( FileUtil::writeFile( modelFolder.join( "pair.bin" ), reinterpret_cast<const uint8*>( arrPosition ), sizeof( arrPosition ) ).has_value() == false )
            return false;
        const string                              texture = bTextured ? R"(, "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 }, "metallicFactor": 0 })" : "";
        StringBuilder<constant::buffer::kMax2048> json;
        json.appendFormat( R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [ 0 ] } ], "nodes": [ { "mesh": 0 } ],
            "buffers": [ { "uri": "pair.bin", "byteLength": 72 } ],
            "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 36 } ],
            "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] },
                           { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] } ],
            "images": [ { "uri": "../textures/pair/wood.png", "mimeType": "image/png" } ],
            "textures": [ { "source": 0 } ],
            "materials": [ { "name": "Wood", "alphaMode": "MASK", "alphaCutoff": 0.3, "doubleSided": true%# }, { "name": "Stone", "pbrMetallicRoughness": { "baseColorFactor": [ 0.5, 0.5, 0.5, 1 ] } } ],
            "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "material": 0 }, { "attributes": { "POSITION": 1 }, "material": 1 } ] } ] })",
                           texture );
        outSourcePath = modelFolder.join( "pair.gltf" );
        return FileUtil::writeFile( outSourcePath, json.view() ).has_value();
    }
} // namespace

/**
 * @brief [ModelImportSectionsTest] 텍스처 머티리얼이 있고 머티리얼이 둘이면 머티리얼마다 구간이 되고 PBR 머티리얼 표가 glTF 순서로 찬다
 * @details 첫 머티리얼만 쓰던 때는 돌 면이 나무 텍스처로 그려졌다(Quaternius 메가키트의 절반이 머티리얼 둘 이상이다).
 */
SW_TEST_CASE( ModelImportSectionsTest, TexturedMultiMaterialGltfSplitsIntoSections )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportSections" );
    AbsolutePath       sourcePath;
    SW_REQUIRE_TRUE( writeTwoMaterialGltf( root.join( constant::path::kContentRawFolder ), true, sourcePath ) );

    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImporter::readModelAsset( sourcePath, ModelImportRule{}, result ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, result._listPBRMaterial.size() );
    SW_EXPECT_EQUAL( string( "wood" ), result._listPBRMaterial[0]._name );
    SW_EXPECT_EQUAL( string( "wood_albedo" ), result._listPBRMaterial[0]._albedo._fileStem );
    SW_EXPECT_TRUE( result._listPBRMaterial[0]._bAlphaCutoff == SW_TRUE ); // alphaMode MASK — 잎 · 꽃이 네모로 그려지지 않는다
    SW_EXPECT_NEAR( 0.3f, result._listPBRMaterial[0]._alphaCutoff, 1e-6f );
    SW_EXPECT_TRUE( result._listPBRMaterial[0]._bTwoSided == SW_TRUE );
    SW_EXPECT_TRUE( result._listPBRMaterial[1]._bAlphaCutoff == SW_FALSE );
    SW_EXPECT_NEAR( 0.5f, result._listPBRMaterial[1]._baseColor._x, 1e-6f );
    SW_EXPECT_TRUE( result._pbrMaterial._bPresent == SW_FALSE ); // 구간 없는 메시의 머티리얼은 쓰지 않는다
    SW_REQUIRE_EQUAL( size_t{ 2 }, result._listSection.size() );
    SW_EXPECT_EQUAL( string( "wood" ), result._listSection[0]._fileStem );
    SW_EXPECT_EQUAL( string( "stone" ), result._listSection[1]._fileStem );
    SW_EXPECT_EQUAL( uint32{ 3 }, result._listSection[1]._firstIndex );
    SW_EXPECT_EQUAL( uint32{ 3 }, result._listSection[1]._indexCount );
    SW_EXPECT_EQUAL( size_t{ 2 }, result._mesh._listSection.size() );
    // 구간은 원본의 날 머티리얼 이름을 든다(파일 이름 꼴 "wood" 가 아니라 "Wood") — 다시 임포트할 때 이름을 지키는 열쇠다.
    SW_EXPECT_EQUAL( string( "Wood" ), result._listSection[0]._sourceMaterial );
    SW_EXPECT_TRUE( result._mesh._listSection[1]._sourceMaterial == hashed_string( "Stone" ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ModelImportSectionsTest] 관절 사이의 관절 아닌 노드 변환이 자식 본의 자리에 합쳐진다(glTF 는 관절 사이에 관절 아닌 노드를 허락한다)
 */
SW_TEST_CASE( ModelImportSectionsTest, NonJointNodeBetweenJointsKeepsTheBonePlace )
{
    const AbsolutePath modelFolder = test::makeScratchPath( "ModelImportJointOffset" ).join( constant::path::kContentRawFolder ).join( "models" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( modelFolder ).has_value() );
    // 위치 3 개(36 바이트) · 관절 번호 3 개(u8x4, 12 바이트) · 가중치 3 개(f32x4, 48 바이트).
    vector<uint8> listByte( 96, 0 );
    const float32 arrPosition[9]{ 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    const float32 arrWeight[12]{ 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
    Memory::copy( listByte.data(), arrPosition, sizeof( arrPosition ) );
    listByte[36 + 8] = 1; // 셋째 정점은 둘째 관절
    Memory::copy( listByte.data() + 48, arrWeight, sizeof( arrWeight ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( modelFolder.join( "rig.bin" ), listByte.data(), listByte.size() ).has_value() );
    const string_view  json       = R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [ 0, 3 ] } ],
        "nodes": [ { "name": "Hips", "children": [ 1 ] }, { "name": "Offset", "translation": [ 0, 2, 0 ], "children": [ 2 ] }, { "name": "Spine", "translation": [ 0, 1, 0 ] },
                   { "name": "Body", "mesh": 0, "skin": 0 } ],
        "skins": [ { "joints": [ 0, 2 ] } ],
        "buffers": [ { "uri": "rig.bin", "byteLength": 96 } ],
        "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 12 }, { "buffer": 0, "byteOffset": 48, "byteLength": 48 } ],
        "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] },
                       { "bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4" }, { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4" } ],
        "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2 } } ] } ] })";
    const AbsolutePath sourcePath = modelFolder.join( "rig.gltf" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourcePath, json ).has_value() );

    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImporter::readModelAsset( sourcePath, ModelImportRule{}, result ) );
    const optional<uint32> spine = result._skeleton.findBoneIndex( hashed_string( "Spine" ) );
    SW_REQUIRE_TRUE( spine.has_value() );
    SW_EXPECT_EQUAL( 0, result._skeleton.getBone( *spine )._parentIndex );
    SW_EXPECT_NEAR( 3.0f, result._skeleton.getBone( *spine )._referencePose._translation._y, 1e-5f );
}

/**
 * @brief [ModelImportSectionsTest] 산출물 쓰기가 도중에 지면 앞 판(`.mesh` · 옆 파일)이 그대로 돌아오고 반쯤 쓴 새 판이 남지 않는다
 * @details 스킨드 모델에 파쇄 규칙을 걸면 `.mesh` 를 쓴 뒤 파쇄 단계에서 진다 — 예전에는 옆 폴더를 먼저 비우고 하나씩 써서 메시만 새 판으로 남았다.
 */
SW_TEST_CASE( ModelImportSectionsTest, FailedImportKeepsThePreviousResult )
{
    SW_EXPECT_LOG( "ModelImporter.FractureRuleMatchedSkinned" );
    const test::EditorScratchDomain domain;
    const AbsolutePath              modelFolder = test::makeScratchPath( constant::path::kContentRawFolder ).join( "models" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( modelFolder ).has_value() );
    vector<uint8> listByte( 96, 0 );
    const float32 arrPosition[9]{ 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    const float32 arrWeight[12]{ 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
    Memory::copy( listByte.data(), arrPosition, sizeof( arrPosition ) );
    Memory::copy( listByte.data() + 48, arrWeight, sizeof( arrWeight ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( modelFolder.join( "rig.bin" ), listByte.data(), listByte.size() ).has_value() );
    const string_view  json       = R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [ 0, 1 ] } ],
        "nodes": [ { "name": "Hips" }, { "name": "Body", "mesh": 0, "skin": 0 } ],
        "skins": [ { "joints": [ 0 ] } ],
        "buffers": [ { "uri": "rig.bin", "byteLength": 96 } ],
        "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 12 }, { "buffer": 0, "byteOffset": 48, "byteLength": 48 } ],
        "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] },
                       { "bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4" }, { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4" } ],
        "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2 } } ] } ] })";
    const AbsolutePath sourcePath = modelFolder.join( "rig.gltf" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourcePath, json ).has_value() );
    const AbsolutePath meshPath = domain.makeDiskPath( "models/rig.mesh" );
    const AbsolutePath sidePath = domain.makeDiskPath( "models/rig/old.anim" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( meshPath, "previous mesh" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sidePath, "previous clip" ).has_value() );

    ModelImportRule rule{};
    rule._bFracture = SW_TRUE; // 스킨드 모델은 파쇄하지 않는다 — `.mesh` 를 쓴 뒤 진다
    SW_EXPECT_FALSE( ModelImporter::importModel( editor::getSubsystem<AssetPaths>(), sourcePath, rule, meshPath ) );

    string meshText;
    string sideText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( meshPath, meshText ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( sidePath, sideText ).has_value() );
    SW_EXPECT_TRUE( meshText == "previous mesh" );
    SW_EXPECT_TRUE( sideText == "previous clip" );
    vector<AbsolutePath> listSide;
    SW_REQUIRE_TRUE( ModelImporter::collectSideFiles( meshPath, listSide ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listSide.size() );
}

/**
 * @brief [ModelImportSectionsTest] 장비 메시의 원본 해시는 몸 메시의 내용을 따른다 — 몸을 다시 임포트하면 장비도 어긋남이다(스탬프 · DDC 열쇠)
 */
SW_TEST_CASE( ModelImportSectionsTest, SourceHashFollowsTheBodyMesh )
{
    const test::EditorScratchDomain domain;
    AbsolutePath                    sourcePath;
    SW_REQUIRE_TRUE( writeTwoMaterialGltf( domain.makeDiskPath( "garment" ), false, sourcePath ) );
    ModelImportRule rule{};
    rule._bodySurface = test::EditorScratchDomain::makeID( "body.mesh" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.mesh" ), "body one" ).has_value() );
    const expected<ModelImportHashInput> collected = ModelImportHashInput::collect();
    SW_REQUIRE_TRUE( collected.has_value() );
    const ModelImportHashInput& input = *collected;
    AssetImportInputList       recorded;
    const uint64               before = ModelImporter::computeSourceHash( sourcePath, rule, input, recorded );
    SW_EXPECT_TRUE( before != 0 );
    // 몸 메시는 에셋 입력으로 기록된다(정체성이 없는 임시 에셋이라 경로 id — 정체성이 있으면 GUID 참조다)
    SW_EXPECT_TRUE( ( recorded._listAssetID == vector<string>{ AssetPaths::normalizeAssetID( rule._bodySurface ) } ) );
    AssetImportInputList again;
    SW_EXPECT_EQUAL( before, ModelImporter::computeSourceHash( sourcePath, rule, input, again ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.mesh" ), "body two" ).has_value() );
    SW_EXPECT_TRUE( before != ModelImporter::computeSourceHash( sourcePath, rule, input, again ) );
}

/**
 * @brief [ModelImportSectionsTest] 텍스처 없는 머티리얼만 여럿이면 구간 없이 색을 정점에 구운 메시 하나다(로우폴리 팩의 색 머티리얼)
 */
SW_TEST_CASE( ModelImportSectionsTest, UntexturedMultiMaterialGltfStaysOneMesh )
{
    const AbsolutePath root = test::makeScratchPath( "ModelImportSectionsFlat" );
    AbsolutePath       sourcePath;
    SW_REQUIRE_TRUE( writeTwoMaterialGltf( root.join( constant::path::kContentRawFolder ), false, sourcePath ) );

    ModelImportResult result;
    SW_REQUIRE_TRUE( ModelImporter::readModelAsset( sourcePath, ModelImportRule{}, result ) );
    SW_EXPECT_TRUE( result._listPBRMaterial.empty() );
    SW_EXPECT_TRUE( result._listSection.empty() );
    SW_EXPECT_TRUE( result._mesh._listSection.empty() );
    SW_EXPECT_EQUAL( size_t{ 6 }, result._mesh._listVertex.size() );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ModelImportSectionsTest] 옆 폴더 아래에 결과를 두는 다른 원본의 결과는 이 모델의 것이 아니다 — 모으기 · 해시에 들지 않고, 이 모델만 다시 임포트해도 지워지지 않는다
 */
SW_TEST_CASE( ModelImportSectionsTest, SideFolderKeepsNestedSourceResults )
{
    const AbsolutePath root       = test::makeScratchPath( "ModelImportNested" ).join( constant::path::kContentFolder );
    const AbsolutePath sourceRoot = AssetIdentityRules::makeImportSourceRoot( root );
    const auto         write      = []( const AbsolutePath& treeRoot, string_view path )
    { return FileUtil::writeFile( treeRoot.join( path ), path ).has_value(); };
    SW_REQUIRE_TRUE( write( sourceRoot, "models/hero.glb" ) && write( sourceRoot, "models/hero/sword.glb" ) && write( sourceRoot, "models/hero/readme.txt" ) );
    SW_REQUIRE_TRUE( write( root, "models/hero.mesh" ) && write( root, "models/hero/hero.animset.xml" ) && write( root, "models/hero/parts/cape.mesh" ) );
    SW_REQUIRE_TRUE( write( root, "models/hero/sword.mesh" ) && write( root, "models/hero/sword.fracture" ) && write( root, "models/hero/sword/parts/hilt.mesh" ) );

    const AbsolutePath   heroMesh = root.join( "models/hero.mesh" );
    vector<AbsolutePath> listSide;
    SW_REQUIRE_TRUE( ModelImporter::collectSideFiles( heroMesh, listSide ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSide.size() );
    SW_EXPECT_TRUE( listSide[0].str().find( "hero/hero.animset.xml" ) != string::npos );
    SW_EXPECT_TRUE( listSide[1].str().find( "hero/parts/cape.mesh" ) != string::npos );

    vector<AbsolutePath> listImported; // 결과 해시가 섞는 목록이다(`IRawAssetImporter::computeImportedHash`)
    ModelImporter::collectImportedFiles( heroMesh, listImported );
    SW_EXPECT_EQUAL( size_t{ 3 }, listImported.size() );
    for ( const AbsolutePath& file : listImported )
    {
        SW_EXPECT_TRUE( file.str().find( "sword" ) == string::npos );
    }

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [ModelImportSectionsTest] 스킨 없는 VRM 은 표정이 있어도 얼굴 리그 파일을 쓰지 않고, 그래서 구간 프리팹도 그 파일을 가리키지 않는지 검증
 * @details 아바타 파일은 스킨드 모델만 쓴다. 프리팹이 따로 판정하면 쓰지 않은 `.facial.xml` 을 가리키는 FacialAnimationComponent 가 들어간다.
 */
SW_TEST_CASE( ModelImportSectionsTest, UnskinnedVrmHasNoFacialRig )
{
    ModelImportResult result{};
    result._avatar._listExpression.emplace_back();
    result._bSkinned = SW_FALSE;
    SW_EXPECT_FALSE( ModelImportVrm::writesFacialRig( result ) );
    SW_EXPECT_FALSE( ModelImportVrm::writesSpringRig( result ) );
    result._bSkinned = SW_TRUE;
    SW_EXPECT_TRUE( ModelImportVrm::writesFacialRig( result ) );
}

/**
 * @brief [ModelImportSectionsTest] 툰 마스크 한 장은 시프트의 r · 외곽선의 g · UV 마스크의 b 를 담고, 없는 원본의 채널은 마스크 없이 내던 값이다
 */
SW_TEST_CASE( ModelImportSectionsTest, ToonMaskPacksOneChannelFromEachSource )
{
    const auto makeImage = []( int32 width, int32 height, uint8 value )
    {
        RawImageData image;
        image._width              = width;
        image._height             = height;
        image._sourceChannelCount = RawImageData::kChannelCount;
        image._bytes.assign( static_cast<size_t>( width * height * RawImageData::kChannelCount ), value );
        return image;
    };
    const RawImageData shift   = makeImage( 1, 1, 10 );
    const RawImageData outline = makeImage( 2, 2, 20 );

    RawImageData mask;
    SW_REQUIRE_TRUE( ToonMaterialDef::packMaskImage( &shift, &outline, nullptr, mask ) );
    SW_EXPECT_EQUAL( 2, mask._width );
    SW_EXPECT_EQUAL( 2, mask._height );
    const vector<uint8> listExpected{ 10, 20, 255, 255, 10, 20, 255, 255, 10, 20, 255, 255, 10, 20, 255, 255 };
    SW_EXPECT_TRUE( mask._bytes == listExpected );

    SW_REQUIRE_TRUE( ToonMaterialDef::packMaskImage( nullptr, nullptr, &shift, mask ) );
    SW_EXPECT_EQUAL( uint8{ 0 }, mask._bytes[0] );
    SW_EXPECT_EQUAL( uint8{ 255 }, mask._bytes[1] );
    SW_EXPECT_EQUAL( uint8{ 10 }, mask._bytes[2] );

    SW_EXPECT_FALSE( ToonMaterialDef::packMaskImage( nullptr, nullptr, nullptr, mask ) );
}

SW_TEST_FILE_END()
