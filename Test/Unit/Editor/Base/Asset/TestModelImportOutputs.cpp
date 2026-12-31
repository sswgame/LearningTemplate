// 모델 임포트 산출물의 자리와 이름 — 형식 폴더, 견본과 다른 칸만 적는 슬롯 머티리얼, 리맵, 꺼낸 이미지의 서술 · 정리, 이름이 겹치면 덮지 않고 진다.
#include "pch.h"

#include "Core/Encoding/Base64Util.h"
#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Asset/AssetImportPathFilter.h"
#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"
#include "Unit/Editor/Base/Asset/ModelImport/ModelImportMaterialTestAccess.h"
#include "Unit/Editor/Base/Asset/ModelImport/ModelImporterTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestModelImportOutputs )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct ModelImportOutputsTestUtil
    {
        static constexpr const utf8* kTemplate = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Template" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_color" type="Color" defaultValue="1 1 1 1" displayName="Base Color" group="Surface" bHdr="0" bSrgb="1"/>
  <item name="_roughness" type="Range" defaultValue="1" min="0.0" max="1.0" group="Surface"/>
  <item name="_albedoMap" type="Texture2D" displayName="Albedo" group="Surface" bSrgb="1"/>
 </_properties>
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_alwaysDefines>
   <item>MATERIAL_DOMAIN_SURFACE</item>
  </_alwaysDefines>
 </_permutations>
</MaterialDef>
)";

        /** @brief 임포터처럼 견본을 읽어 이름 · 거칠기 · 기본색 텍스처를 채운 글입니다. */
        static string makeFull( const utf8* pName, const utf8* pRoughness, const utf8* pAlbedo )
        {
            XMLDocument document;
            SW_EXPECT_TRUE( document.parse( kTemplate ) );
            const XMLNode root = document.getRoot( "MaterialDef" );
            root.setAttribute( "name", pName );
            for ( const XMLNode item : root.findChild( "_properties" ).children( "item" ) )
            {
                if ( item.getAttributeText( "name" ) == "_roughness" )
                    item.setAttribute( "defaultValue", pRoughness );
                if ( item.getAttributeText( "name" ) == "_albedoMap" )
                    item.setAttribute( "assetPath", pAlbedo );
            }
            return document.saveToString();
        }

        /** @brief 작업 도메인의 모델 원본 하나(`scratch/raw/<이름>/models/crate.gltf` → `scratch/<이름>/models/crate.mesh`)이고, 사라질 때 원본 · 산출물을 지웁니다. */
        struct ScratchModel
        {
            string       _domain;
            AbsolutePath _sourcePath;
            AbsolutePath _meshPath;
            AbsolutePath _sideFolder;

            explicit ScratchModel( const utf8* pDomain )
                : _domain{ pDomain }
            {
                _sourcePath = AssetPaths::getScratchFolderPath().join( "raw" ).join( _domain ).join( "models/crate.gltf" );
                _meshPath   = ModelImporter::makeImportedModelPath( EditorPaths::findContentRootOf( _sourcePath ).value_or( AbsolutePath{} ), _sourcePath );
                _sideFolder = ModelImporter::makeImportedSideFolder( _meshPath );
            }
            ~ScratchModel()
            {
                const AbsolutePath& scratch = AssetPaths::getScratchFolderPath();
                (void)FileUtil::removeFolder( scratch.join( "raw" ).join( _domain ) );
                (void)FileUtil::removeFolder( scratch.join( _domain ) );
            }
            ScratchModel( const ScratchModel& )            = delete;
            ScratchModel& operator=( const ScratchModel& ) = delete;

            AbsolutePath makeImagePath( string_view fileName ) const { return AssetPaths::getScratchFolderPath().join( "raw" ).join( _domain ).join( "textures/crate" ).join( fileName ); }
        };

        /**
         * @brief 삼각형 둘(머티리얼 0 · 1)인 glTF 를 씁니다. 머티리얼 0 이 내장 이미지 @p image 를 기본색으로 읽는다.
         * @param firstMaterial · secondMaterial glTF 머티리얼 이름입니다.
         */
        static bool writeCrate( const AbsolutePath& sourcePath, string_view image, string_view firstMaterial, string_view secondMaterial )
        {
            const float32 arrPosition[18]{ 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0, 1, 0, 0, 1 };
            string        json = R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [ 0 ] } ], "nodes": [ { "mesh": 0 } ],
                "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 36 } ],
                "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] },
                               { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] } ],
                "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "material": 0 }, { "attributes": { "POSITION": 1 }, "material": 1 } ] } ],
                "textures": [ { "source": 0 } ],
                "buffers": [ { "byteLength": 72, "uri": "data:application/octet-stream;base64,)";
            json.append( Base64Util::encode( reinterpret_cast<const uint8*>( arrPosition ), sizeof( arrPosition ) ) );
            json.append( R"(" } ], "images": [ { "uri": "data:image/png;base64,YWJj", "name": ")" ).append( image );
            json.append( R"(" } ], "materials": [ { "name": ")" ).append( firstMaterial );
            json.append( R"(", "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } }, { "name": ")" ).append( secondMaterial ).append( R"(" } ] })" );
            return FileUtil::writeFile( sourcePath, json ).has_value();
        }

        static ModelImportTexture makeImage( const utf8* pStem, uint8 firstByte )
        {
            ModelImportTexture texture;
            texture._fileStem  = pStem;
            texture._extension = ".png";
            texture._bytes     = vector<uint8>{ firstByte, 2, 3 };
            return texture;
        }
    };
} // namespace

/**
 * @brief [ModelImportOutputsTest] 클립 · 머티리얼 · 리그는 텍스처와 같은 규칙(`<도메인>/<형식>/<모델의 상대 경로>/`)의 폴더에 놓인다
 */
SW_TEST_CASE( ModelImportOutputsTest, FormatFoldersMirrorTheModelPath )
{
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "ModelImportOutputsFolders" ).join( constant::path::kContentFolder );
    const AbsolutePath sideFolder = AssetPaths::joinContentPath( root, "common/models/kaykit/knight" );
    SW_EXPECT_TRUE( ModelImporter::makeImportedFormatFolder( sideFolder, ".animclip" ) == AssetPaths::joinContentPath( root, "common/animation/kaykit/knight" ) );
    SW_EXPECT_TRUE( ModelImportMaterial::makeSlotPath( sideFolder, "steel" ) == AssetPaths::joinContentPath( root, "common/materials/kaykit/knight/steel.material" ) );
    SW_EXPECT_TRUE( ModelImporter::makeImportedSkeletonPath( sideFolder, "knight" ) == AssetPaths::joinContentPath( root, "common/rigs/kaykit/knight/knight.skeleton.xml" ) );
}

/**
 * @brief [ModelImportOutputsTest] 머티리얼 글은 견본과 다른 칸만 적고 이름은 슬롯 이름이다(형식 · 표시 이름 · 셰이더는 부모 것)
 */
SW_TEST_CASE( ModelImportOutputsTest, MaterialKeepsOnlyDifferences )
{
    using Util          = ModelImportOutputsTestUtil;
    const string parent = "engine/materials/default/pbr_material.material";
    string       text;
    SW_REQUIRE_TRUE( ModelImportMaterialTestAccess::tryMakeMaterialDeltaText( Util::makeFull( "mi_trim", "0.5", "common/textures/a.dds" ), Util::kTemplate, parent, "mi_trim", text ) );
    SW_EXPECT_TRUE( StringUtil::contains( text, "name=\"mi_trim\"" ) );
    SW_EXPECT_TRUE( StringUtil::contains( text, "defaultValue=\"0.5\"" ) );
    SW_EXPECT_TRUE( StringUtil::contains( text, "assetPath=\"common/textures/a.dds\"" ) );
    SW_EXPECT_FALSE( StringUtil::contains( text, "displayName" ) );
    SW_EXPECT_FALSE( StringUtil::contains( text, "shaderPath" ) );
    SW_EXPECT_FALSE( StringUtil::contains( text, "_color" ) );
    SW_EXPECT_FALSE( StringUtil::contains( text, "_permutations" ) );
    SW_EXPECT_EQUAL( parent, DataInheritance::findBasePath( text ) );
}

/**
 * @brief [ModelImportOutputsTest] 슬롯 머티리얼 → 견본을 펼치면 채운 값 그대로이고, 인스턴스 값은 머티리얼을 고치지 않는다
 */
SW_TEST_CASE( ModelImportOutputsTest, SlotRoundTripsAndInstanceValuesDoNotMix )
{
    using Util = ModelImportOutputsTestUtil;
    const test::EditorScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "template.material" ), Util::kTemplate ).has_value() );
    const string templateID = test::EditorScratchDomain::makeID( "template.material" );
    string       slotText;
    SW_REQUIRE_TRUE( ModelImportMaterialTestAccess::tryMakeMaterialDeltaText( Util::makeFull( "slot_a", "0.5", "common/textures/a.dds" ), Util::kTemplate, templateID, "slot_a", slotText ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "slot_a.material" ), slotText ).has_value() );

    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromAsset( AssetID{ test::EditorScratchDomain::makeID( "slot_a.material" ) } ) );
    SW_EXPECT_EQUAL( string( "slot_a" ), material->getName() );
    SW_EXPECT_EQUAL( string( "engine/shaders/surface/pbr_lit.hlsl" ), material->getShaderPath() );
    const MaterialProperty* pRoughness = material->findProperty( hashed_string( "_roughness" ) );
    const MaterialProperty* pAlbedo    = material->findProperty( hashed_string( "_albedoMap" ) );
    const MaterialProperty* pColor     = material->findProperty( hashed_string( "_color" ) );
    SW_REQUIRE_TRUE( pRoughness != nullptr && pAlbedo != nullptr && pColor != nullptr );
    SW_EXPECT_EQUAL( string( "0.5" ), pRoughness->_defaultValue );
    SW_EXPECT_EQUAL( string( "common/textures/a.dds" ), pAlbedo->_assetPath );
    SW_EXPECT_EQUAL( string( "Base Color" ), pColor->_displayName );
    SW_EXPECT_TRUE( pColor->_shaderType == MaterialPropertyType::Float4 ); // 파일에 적지 않은 칸 형식

    shared_ptr<MaterialInstance> first  = MaterialInstance::create( material.get() );
    shared_ptr<MaterialInstance> second = MaterialInstance::create( material.get() );
    SW_REQUIRE_TRUE( first->setParameter( hashed_string( "_roughness" ), "0.125" ) );
    SW_EXPECT_EQUAL( string( "0.5" ), material->findProperty( hashed_string( "_roughness" ) )->_defaultValue );
    string firstValue;
    string secondValue;
    SW_REQUIRE_TRUE( first->tryGetParameter( hashed_string( "_roughness" ), firstValue ) );
    SW_REQUIRE_TRUE( second->tryGetParameter( hashed_string( "_roughness" ), secondValue ) );
    SW_EXPECT_EQUAL( string( "0.125" ), firstValue );
    SW_EXPECT_EQUAL( string( "0.5" ), secondValue );
}

/**
 * @brief [ModelImportOutputsTest] 원본 `.meta` 의 머티리얼 리맵(`_listMaterialRemap`)에 오른 슬롯은 손 머티리얼(GUID 참조)을 가리키고, 나머지 슬롯은 견본을 부모로 값을 든다
 * @details 유니티 ModelImporter 의 externalObjects 자리다.
 */
SW_TEST_CASE( ModelImportOutputsTest, MaterialRemapPointsTheSlotAtTheHandMaterial )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "remapslot" };
    SW_REQUIRE_TRUE( FileUtil::writeFile( model._sourcePath, "gltf" ).has_value() );
    AssetMaterialRemap remap;
    remap._slot     = "body";
    remap._material = AssetIndex::makeReferenceText( AssetGUID::create() );
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( model._sourcePath, AssetGUID::create(), {}, { remap } ) );

    const string parent = "engine/materials/default/pbr_material.material";
    AssetMeta    sourceMeta;
    SW_REQUIRE_TRUE( AssetImportPathFilter::readSourceMeta( model._sourcePath, sourceMeta ) );
    for ( const utf8* pSlot : { "body", "trim" } )
    {
        SW_REQUIRE_TRUE( ModelImportMaterial::writeSlotMaterial( Util::makeFull( pSlot, "0.5", "common/textures/a.dds" ), Util::kTemplate, parent, pSlot, sourceMeta, model._sideFolder ) );
    }
    string body;
    string trim;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ModelImportMaterial::makeSlotPath( model._sideFolder, "body" ), body ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ModelImportMaterial::makeSlotPath( model._sideFolder, "trim" ), trim ).has_value() );
    SW_EXPECT_EQUAL( remap._material, DataInheritance::findBasePath( body ) );
    SW_EXPECT_FALSE( StringUtil::contains( body, "_properties" ) );
    SW_EXPECT_EQUAL( parent, DataInheritance::findBasePath( trim ) );
    SW_EXPECT_TRUE( StringUtil::contains( trim, "defaultValue=\"0.5\"" ) );
}

/**
 * @brief [ModelImportOutputsTest] 꺼낸 이미지는 모델의 텍스처 원본 폴더에 제 이름으로 놓이고, 서술은 쓰임과 경로에서 나온 GUID 를 든다. 다른 쓰임은 이름에 쓰임을 붙이고, 같은 이름의 다른 이미지는 덮지 않는다
 */
SW_TEST_CASE( ModelImportOutputsTest, ExtractedImageKeepsItsNameAndNeverOverwrites )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "extractimage" };
    const AbsolutePath       folder = ModelImportMaterial::makeRawTextureFolder( model._sourcePath );
    SW_REQUIRE_TRUE( folder == model.makeImagePath( "bark.png" ).getParent() );

    string color;
    string again;
    string normal;
    SW_REQUIRE_TRUE( ModelImportMaterial::writeEmbeddedImage( Util::makeImage( "bark", 1 ), TextureType::Color, folder, color ) );
    SW_REQUIRE_TRUE( ModelImportMaterial::writeEmbeddedImage( Util::makeImage( "bark", 1 ), TextureType::Color, folder, again ) );
    SW_REQUIRE_TRUE( ModelImportMaterial::writeEmbeddedImage( Util::makeImage( "bark", 1 ), TextureType::Normal, folder, normal ) );
    SW_EXPECT_EQUAL( string( "scratch/extractimage/textures/crate/bark.dds" ), color );
    SW_EXPECT_EQUAL( color, again );
    SW_EXPECT_EQUAL( string( "scratch/extractimage/textures/crate/bark_normal.dds" ), normal );

    AssetMeta meta;
    SW_REQUIRE_TRUE( AssetImportPathFilter::readSourceMeta( model.makeImagePath( "bark.png" ), meta ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, meta._listImportOverride.size() );
    SW_EXPECT_EQUAL( string( TextureImportConfig::kTypeKey ), meta._listImportOverride[0]._key );
    SW_EXPECT_EQUAL( string( R"("Color")" ), meta._listImportOverride[0]._value );
    SW_EXPECT_TRUE( AssetImportPipeline::isExtractedSource( model.makeImagePath( "bark.png" ) ) );

    SW_EXPECT_LOG( "ModelImporter.ImageNameTaken" );
    SW_EXPECT_FALSE( ModelImportMaterial::writeEmbeddedImage( Util::makeImage( "bark", 9 ), TextureType::Color, folder, again ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( model.makeImagePath( "bark.png" ), bytes ).has_value() );
    SW_EXPECT_EQUAL( uint8{ 1 }, bytes[0] );
}

/**
 * @brief [ModelImportOutputsTest] 다시 임포트하면 이름이 바뀐 이미지 · 머티리얼의 앞 판이 그 모델의 폴더에서 사라지고, 있던 서술의 GUID 는 그대로다. 꺼낸 이미지가 빠지면 결과가 다 선 것이 아니다
 * @details 음성 대조: 꺼낸 이미지를 이 모델의 결과로 세지 않으면 이름이 바뀔 때마다 옛 이미지와 그 서술이 남는다.
 */
SW_TEST_CASE( ModelImportOutputsTest, ReimportClearsRenamedOutputs )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "reimportnames" };
    const AssetPaths&        assetPaths = editor::EditorSubsystem::getSubsystem<AssetPaths>();
    SW_REQUIRE_TRUE( Util::writeCrate( model._sourcePath, "Bark", "Wood", "Stone" ) );
    SW_REQUIRE_TRUE( ModelImporter::importModel( assetPaths, model._sourcePath, ModelImportRule{}, model._meshPath ) );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( model.makeImagePath( "bark.png" ) ) );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( ModelImportMaterial::makeSlotPath( model._sideFolder, "wood" ) ) );
    SW_EXPECT_TRUE( ModelImporter::hasAllOutputs( model._meshPath ) );
    // 같은 폴더의 손 텍스처는 이 모델의 것이 아니다.
    const AbsolutePath handPath = model.makeImagePath( "hand.png" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( handPath, "hand" ).has_value() && AssetMeta::saveSidecar( handPath, AssetGUID::create() ) );

    SW_REQUIRE_TRUE( Util::writeCrate( model._sourcePath, "Oak", "Plank", "Stone" ) );
    SW_REQUIRE_TRUE( ModelImporter::importModel( assetPaths, model._sourcePath, ModelImportRule{}, model._meshPath ) );
    SW_EXPECT_FALSE( FileUtil::exists( model.makeImagePath( "bark.png" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( AssetMeta::makePath( model.makeImagePath( "bark.png" ) ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( ModelImportMaterial::makeSlotPath( model._sideFolder, "wood" ) ) );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( model.makeImagePath( "oak.png" ) ) );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( ModelImportMaterial::makeSlotPath( model._sideFolder, "plank" ) ) );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( handPath ) );
    SW_EXPECT_TRUE( ModelImporter::hasAllOutputs( model._meshPath ) );

    SW_REQUIRE_TRUE( FileUtil::removeFile( model.makeImagePath( "oak.png" ) ).has_value() );
    SW_EXPECT_FALSE( ModelImporter::hasAllOutputs( model._meshPath ) );
}

/**
 * @brief [ModelImportOutputsTest] 규칙이 켜면 메시 옆에 미리 합친 충돌 에셋이 나와 결과 목록에 들고, 끄고 다시 임포트하면 사라진다. 켠 규칙만 원본 해시가 다르다
 * @details 음성 대조: 끈 규칙이 이전 파일을 지우지 않으면 메시와 어긋난 충돌이 남는다.
 */
SW_TEST_CASE( ModelImportOutputsTest, MeshCollisionFollowsTheRule )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "meshcollision" };
    const AssetPaths&        assetPaths = editor::EditorSubsystem::getSubsystem<AssetPaths>();
    SW_REQUIRE_TRUE( Util::writeCrate( model._sourcePath, "Bark", "Wood", "Stone" ) );
    ModelImportRule rule;
    rule._bMeshCollision = SW_TRUE;
    SW_EXPECT_NOT_EQUAL( ModelImportRule{}.makeAnimationHashText(), rule.makeAnimationHashText() );
    SW_REQUIRE_TRUE( ModelImporter::importModel( assetPaths, model._sourcePath, rule, model._meshPath ) );

    const AbsolutePath   collisionPath = FileUtil::toDiskPath( MeshCollisionAsset::makePathForMesh( model._meshPath.str() ) );
    vector<AbsolutePath> listImported;
    ModelImporter::collectImportedFiles( model._meshPath, listImported );
    SW_EXPECT_TRUE( VectorUtil::contains( listImported, collisionPath ) );
    const shared_ptr<const MeshCollisionAsset> asset = SharedAssetCache<MeshCollisionAsset>::load( "scratch/meshcollision/models/crate.meshcollision" ).snapshot();
    SW_REQUIRE_NOT_NULL( asset.get() );
    SW_EXPECT_EQUAL( size_t{ 4 }, asset->_listPoint.size() ); // 삼각형 둘이 변 하나를 나눠 쓴다
    SW_EXPECT_EQUAL( size_t{ 6 }, asset->_listIndex.size() );

    SW_REQUIRE_TRUE( ModelImporter::importModel( assetPaths, model._sourcePath, ModelImportRule{}, model._meshPath ) );
    SW_EXPECT_FALSE( FileUtil::exists( collisionPath ) );
}

/**
 * @brief [ModelImportOutputsTest] 첫 임포트의 프리팹이 산출물을 GUID 로 가리키고, 원본의 GUID 가 다르면 원본 해시가 다르다
 * @details 음성 대조: 색인에 산출물이 없던 첫 임포트는 경로를, 다시 임포트하면 GUID 를 적어 같은 원본의 결과가 갈렸다.
 */
SW_TEST_CASE( ModelImportOutputsTest, FirstImportRefersToOutputsByIdentity )
{
    using Util = ModelImportOutputsTestUtil;
    const test::ScopedAssetIndex scopedIndex; // 산출물은 작업 도메인이라 사본에 없다. 빈 색인을 걸면 임포트가 처음 읽는 기본 에셋 표의 참조가 풀리지 않는다
    const Util::ScratchModel     model{ "firstreference" };
    SW_REQUIRE_TRUE( Util::writeCrate( model._sourcePath, "Bark", "Wood", "Stone" ) );
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( model._sourcePath, AssetGUID::create() ) );
    SW_REQUIRE_TRUE( ModelImporter::importModel( editor::EditorSubsystem::getSubsystem<AssetPaths>(), model._sourcePath, ModelImportRule{}, model._meshPath ) );

    AssetMeta sourceMeta;
    SW_REQUIRE_TRUE( AssetImportPathFilter::readSourceMeta( model._sourcePath, sourceMeta ) );
    string prefab;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( model._sideFolder.join( "crate.prefab.xml" ), prefab ).has_value() );
    for ( const utf8* pOutput : { ".mesh", "/materials/wood.material", "/materials/stone.material" } )
    {
        const optional<AssetGUID> guid = sourceMeta.findOutputGUID( pOutput );
        SW_REQUIRE_TRUE( guid.has_value() );
        SW_EXPECT_TRUE( StringUtil::contains( prefab, AssetIndex::makeReferenceText( *guid ) ) );
    }
    SW_EXPECT_FALSE( StringUtil::contains( prefab, "scratch/" ) );

    const expected<ModelImporter::ImportHashInput> hashInput = ModelImporter::ImportHashInput::collect();
    SW_REQUIRE_TRUE( hashInput.has_value() );
    AssetImportInputList recorded;
    const uint64         before = ModelImporter::computeSourceHash( model._sourcePath, ModelImportRule{}, *hashInput, recorded );
    SW_REQUIRE_TRUE( before != 0 && AssetMeta::saveSidecar( model._sourcePath, AssetGUID::create() ) );
    SW_EXPECT_TRUE( before != ModelImporter::computeSourceHash( model._sourcePath, ModelImportRule{}, *hashInput, recorded ) );
}

/**
 * @brief [ModelImportOutputsTest] 모델 원본을 옮기면 꺼낸 이미지와 그 서술만 새 이미지 폴더로 따라가고 손 텍스처는 남는다
 */
SW_TEST_CASE( ModelImportOutputsTest, MovedModelTakesOnlyItsExtractedImages )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "movemodel" };
    string                   assetPath;
    SW_REQUIRE_TRUE( ModelImportMaterial::writeEmbeddedImage( Util::makeImage( "bark", 1 ), TextureType::Color, ModelImportMaterial::makeRawTextureFolder( model._sourcePath ), assetPath ) );
    const AbsolutePath handPath = model.makeImagePath( "hand.png" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( handPath, "hand" ).has_value() && AssetMeta::saveSidecar( handPath, AssetGUID::create() ) );

    const AbsolutePath                       barkPath    = model.makeImagePath( "bark.png" );
    const AbsolutePath                       newBarkPath = barkPath.getParent().getParent().join( "box/bark.png" );
    vector<pair<AbsolutePath, AbsolutePath>> listMove;
    SW_REQUIRE_TRUE( ModelImporter::collectImageMoves( model._sourcePath, model._sourcePath.getParent().join( "box.gltf" ), listMove ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listMove.size() );
    SW_EXPECT_TRUE( listMove[0].first == barkPath && listMove[0].second == newBarkPath );
    SW_EXPECT_TRUE( listMove[1].first == AssetMeta::makePath( barkPath ) && listMove[1].second == AssetMeta::makePath( newBarkPath ) );

    // 모델 곁의 버퍼 · 부가 데이터를 옮기거나 확장자만 바꾸면 이미지 폴더는 그대로다
    listMove.clear();
    SW_EXPECT_TRUE( ModelImporter::collectImageMoves( model._sourcePath.getParent().join( "crate.bin" ), model._sourcePath.getParent().join( "box.bin" ), listMove ) );
    SW_EXPECT_TRUE( ModelImporter::collectImageMoves( model._sourcePath, model._sourcePath.getParent().join( "crate.glb" ), listMove ) );
    SW_EXPECT_TRUE( listMove.empty() );
}

/**
 * @brief [ModelImportOutputsTest] 꺼낼 이미지와 이름이 같은 손 텍스처가 있으면 덮지 않고 임포트가 진다
 */
SW_TEST_CASE( ModelImportOutputsTest, HandTextureWithTheImageNameStopsTheImport )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "handtexture" };
    const AbsolutePath       handPath = model.makeImagePath( "bark.png" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( handPath, "hand" ).has_value() && AssetMeta::saveSidecar( handPath, AssetGUID::create() ) );
    SW_REQUIRE_TRUE( Util::writeCrate( model._sourcePath, "Bark", "Wood", "Stone" ) );
    SW_EXPECT_LOG( "ModelImporter.ImageNameTaken" );
    SW_EXPECT_FALSE( ModelImporter::importModel( editor::EditorSubsystem::getSubsystem<AssetPaths>(), model._sourcePath, ModelImportRule{}, model._meshPath ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( handPath, text ).has_value() );
    SW_EXPECT_EQUAL( string( "hand" ), text );
    SW_EXPECT_FALSE( FileUtil::exists( model._meshPath ) );
}

/**
 * @brief [ModelImportOutputsTest] 한 원본의 두 머티리얼이 같은 파일 이름이 되면(대소문자만 다르다) 번호를 붙이거나 덮지 않고 임포트가 진다
 */
SW_TEST_CASE( ModelImportOutputsTest, MaterialNameClashFails )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "materialclash" };
    SW_REQUIRE_TRUE( Util::writeCrate( model._sourcePath, "Bark", "Wood", "wood" ) );
    ModelImportResult result;
    SW_EXPECT_LOG( "ModelImporter.MaterialNameTaken" );
    SW_EXPECT_FALSE( ModelImporterTestAccess::readModelAsset( model._sourcePath, ModelImportRule{}, result ) );
}

/**
 * @brief [ModelImportOutputsTest] 한 원본의 두 클립이 같은 파일 이름이 되면 임포트가 진다
 */
SW_TEST_CASE( ModelImportOutputsTest, ClipNameClashFails )
{
    using Util = ModelImportOutputsTestUtil;
    const Util::ScratchModel model{ "clipclash" };
    // 위치 3 개(36) · 관절 번호 3 개(12) · 가중치 3 개(48) · 키 시각 2 개(8) · 이동 2 개(24).
    vector<uint8> listByte( 128, 0 );
    const float32 arrPosition[9]{ 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    const float32 arrWeight[12]{ 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 };
    const float32 arrTime[2]{ 0, 1 };
    Memory::copy( listByte.data(), arrPosition, sizeof( arrPosition ) );
    Memory::copy( listByte.data() + 48, arrWeight, sizeof( arrWeight ) );
    Memory::copy( listByte.data() + 96, arrTime, sizeof( arrTime ) );
    string json = R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [ 0, 1 ] } ],
        "nodes": [ { "name": "Hips" }, { "name": "Body", "mesh": 0, "skin": 0 } ], "skins": [ { "joints": [ 0 ] } ],
        "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 12 }, { "buffer": 0, "byteOffset": 48, "byteLength": 48 },
                         { "buffer": 0, "byteOffset": 96, "byteLength": 8 }, { "buffer": 0, "byteOffset": 104, "byteLength": 24 } ],
        "accessors": [ { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [ 0, 0, 0 ], "max": [ 1, 0, 1 ] },
                       { "bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4" }, { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4" },
                       { "bufferView": 3, "componentType": 5126, "count": 2, "type": "SCALAR", "min": [ 0 ], "max": [ 1 ] }, { "bufferView": 4, "componentType": 5126, "count": 2, "type": "VEC3" } ],
        "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2 } } ] } ],
        "animations": [ { "name": "Idle", "channels": [ { "sampler": 0, "target": { "node": 0, "path": "translation" } } ], "samplers": [ { "input": 3, "output": 4 } ] },
                        { "name": "idle", "channels": [ { "sampler": 0, "target": { "node": 0, "path": "translation" } } ], "samplers": [ { "input": 3, "output": 4 } ] } ],
        "buffers": [ { "byteLength": 128, "uri": "data:application/octet-stream;base64,)";
    json.append( Base64Util::encode( listByte.data(), listByte.size() ) ).append( R"(" } ] })" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( model._sourcePath, json ).has_value() );
    ModelImportResult result;
    SW_EXPECT_LOG( "ModelImporter.ClipNameTaken" );
    SW_EXPECT_FALSE( ModelImporterTestAccess::readModelAsset( model._sourcePath, ModelImportRule{}, result ) );
}

SW_TEST_FILE_END()
