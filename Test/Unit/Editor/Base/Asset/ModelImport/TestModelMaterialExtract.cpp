// 모델 머티리얼 꺼내기(Extract Materials) — 손 머티리얼 자리 · GUID(`.meta`), 서술 리맵, 리맵한 슬롯 건너뛰기, 있는 대상 거절, 다시 임포트가 리맵을 따르는지.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Asset/AssetImportPathFilter.h"
#include "Editor/Base/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Asset/ModelImport/ModelMaterialExtract.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/ModelImport/ModelMaterialExtractTestAccess.h"

SW_TEST_FILE_BEGIN( TestModelMaterialExtract )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct ModelMaterialExtractTestUtil
    {
        static constexpr const utf8* kTemplate = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Template" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_properties>
  <item name="_roughness" type="Range" defaultValue="1" min="0.0" max="1.0" group="Surface"/>
 </_properties>
</MaterialDef>
)";
        static constexpr const utf8* kTemplatePath = "engine/materials/default/pbr_material.material";

        /** @brief 작업 도메인의 모델 원본 하나와 그 옆 폴더입니다. 없앨 때 원본 · 산출물 · 꺼낸 머티리얼 폴더를 지운다. */
        struct ScratchModel
        {
            string       _domain;
            AbsolutePath _sourcePath;
            AbsolutePath _sideFolder;

            explicit ScratchModel( const utf8* pDomain )
                : _domain{ pDomain }
            {
                const AbsolutePath& scratch = AssetPaths::getScratchFolderPath();
                _sourcePath                 = scratch.join( "raw" ).join( _domain ).join( "models/crate.glb" );
                _sideFolder                 = ModelImporter::makeImportedSideFolder( ModelImporter::makeImportedModelPath( EditorPaths::findContentRootOf( _sourcePath ).value_or( AbsolutePath{} ), _sourcePath ) );
            }
            ~ScratchModel()
            {
                const AbsolutePath& scratch = AssetPaths::getScratchFolderPath();
                (void)FileUtil::removeFolder( scratch.join( "raw" ).join( _domain ) );
                (void)FileUtil::removeFolder( scratch.join( _domain ) );
            }

            /** @brief 임포트처럼 슬롯 @p pSlot 의 머티리얼(거칠기 @p pRoughness)을 씁니다. 원본 서술의 리맵을 따른다. */
            bool writeSlot( const utf8* pSlot, const utf8* pRoughness ) const
            {
                XMLDocument document;
                if ( document.parse( kTemplate ) == false )
                    return false;
                const XMLNode root = document.getRoot( "MaterialDef" );
                root.setAttribute( "name", pSlot );
                root.findChild( "_properties" ).findChild( "item" ).setAttribute( "defaultValue", pRoughness );
                AssetMeta sourceMeta;
                return AssetImportPathFilter::readSourceMeta( _sourcePath, sourceMeta ) &&
                       ModelImportMaterial::writeSlotMaterial( document.saveToString(), kTemplate, kTemplatePath, pSlot, sourceMeta, _sideFolder );
            }

            /** @brief 원본 서술을 읽습니다. */
            AssetMeta readMeta() const
            {
                string    text;
                AssetMeta meta;
                SW_EXPECT_TRUE( FileUtil::readTextFile( AssetMeta::makePath( _sourcePath ), text ).has_value() );
                SW_EXPECT_TRUE( meta.parseXML( text, "crate.glb.meta" ).has_value() );
                return meta;
            }

        };
    };
} // namespace

/**
 * @brief [ModelMaterialExtractTest] 꺼내기는 슬롯마다 주인 폴더 `materials/<모델>_<슬롯>.material` 에 손 머티리얼과 그 `.meta` 를 쓰고 서술 리맵에 그 GUID 를 적는다.
 *        다시 임포트하면 슬롯이 손 머티리얼을 가리키고, 다시 꺼내면 할 일이 없다
 */
SW_TEST_CASE( ModelMaterialExtractTest, ExtractWritesHandMaterialsAndRemap )
{
    using Util = ModelMaterialExtractTestUtil;
    const Util::ScratchModel model{ "extractmat" };
    SW_REQUIRE_TRUE( FileUtil::writeFile( model._sourcePath, "glb" ).has_value() );
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( model._sourcePath, AssetGUID::create() ) );
    SW_REQUIRE_TRUE( model.writeSlot( "body", "0.5" ) );

    const expected<vector<ModelMaterialSlot>> before = ModelMaterialExtract::collectSlots( model._sourcePath );
    SW_REQUIRE_TRUE( before.has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, before->size() );
    SW_EXPECT_EQUAL( string( "body" ), ( *before )[0]._slot );
    SW_EXPECT_TRUE( ( *before )[0]._material.empty() );

    const AbsolutePath target = ModelMaterialExtractTestAccess::makeExtractPath( model._sourcePath, "body" );
    SW_EXPECT_TRUE( target == AssetPaths::getScratchFolderPath().join( "extractmat/materials/crate_body.material" ) );
    const expected<uint32> extracted = ModelMaterialExtract::extract( model._sourcePath );
    SW_REQUIRE_TRUE( extracted.has_value() );
    SW_EXPECT_EQUAL( uint32{ 1 }, *extracted );

    // 손 머티리얼은 곁 `.meta` 의 GUID 를 갖고, 글은 슬롯 머티리얼의 값 · 부모를 들고 이름만 제 것이다. 부모(`_base`)는 견본의 GUID 참조로 적힌다(`DataInheritance::makeBaseText`).
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( target, text ).has_value() );
    string materialMetaText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( target ), materialMetaText ).has_value() );
    const optional<AssetGUID> materialGUID = AssetMeta::findGUID( materialMetaText );
    SW_REQUIRE_TRUE( materialGUID.has_value() );
    SW_EXPECT_TRUE( StringUtil::contains( text, "name=\"crate_body\"" ) );
    SW_EXPECT_TRUE( StringUtil::contains( text, "defaultValue=\"0.5\"" ) );
    const optional<AssetGUID> templateGUID = AssetIndex::resolveGUID( Util::kTemplatePath );
    SW_REQUIRE_TRUE( templateGUID.has_value() );
    SW_EXPECT_TRUE( StringUtil::contains( text, AssetIndex::makeReferenceText( *templateGUID ) ) );

    const AssetMeta meta = model.readMeta();
    SW_REQUIRE_EQUAL( size_t{ 1 }, meta._listMaterialRemap.size() );
    SW_EXPECT_EQUAL( string( "body" ), meta._listMaterialRemap[0]._slot );
    SW_EXPECT_EQUAL( AssetIndex::makeReferenceText( *materialGUID ), meta._listMaterialRemap[0]._material );

    // 다시 임포트 — 슬롯이 손 머티리얼을 가리킨다. 표에는 리맵이 보이고 다시 꺼낼 것은 없다.
    SW_REQUIRE_TRUE( model.writeSlot( "body", "0.5" ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( ModelImportMaterial::makeSlotPath( model._sideFolder, "body" ), text ).has_value() );
    SW_EXPECT_EQUAL( string( "scratch/extractmat/materials/crate_body.material" ), DataInheritance::findBasePath( text ) ); // 꺼낸 머티리얼은 색인에 올라 있어 GUID 참조가 경로로 풀린다
    const expected<vector<ModelMaterialSlot>> after = ModelMaterialExtract::collectSlots( model._sourcePath );
    SW_REQUIRE_TRUE( after.has_value() && after->size() == 1 );
    SW_EXPECT_EQUAL( meta._listMaterialRemap[0]._material, ( *after )[0]._material );
    const expected<uint32> again = ModelMaterialExtract::extract( model._sourcePath );
    SW_REQUIRE_TRUE( again.has_value() );
    SW_EXPECT_EQUAL( uint32{ 0 }, *again );
}

/**
 * @brief [ModelMaterialExtractTest] 이미 리맵한 슬롯은 건너뛰고, 대상 파일이 하나라도 있으면 아무것도 쓰지 않고 거절한다(손 파일을 덮지 않는다)
 */
SW_TEST_CASE( ModelMaterialExtractTest, RemappedSlotsAreSkippedAndTakenTargetsRefuse )
{
    using Util = ModelMaterialExtractTestUtil;
    const Util::ScratchModel model{ "extractskip" };
    SW_REQUIRE_TRUE( FileUtil::writeFile( model._sourcePath, "glb" ).has_value() );
    AssetMaterialRemap remap;
    remap._slot     = "body";
    remap._material = AssetIndex::makeReferenceText( AssetGUID::create() );
    SW_REQUIRE_TRUE( AssetMeta::saveSidecar( model._sourcePath, AssetGUID::create(), {}, { remap } ) );
    SW_REQUIRE_TRUE( model.writeSlot( "body", "0.5" ) );
    SW_REQUIRE_TRUE( model.writeSlot( "trim", "0.25" ) );
    SW_REQUIRE_TRUE( model.writeSlot( "metal", "0.75" ) );

    // 대상이 있으면 거절 — 다른 슬롯(metal)의 파일도 만들지 않고 서술도 그대로다.
    const AbsolutePath taken = ModelMaterialExtractTestAccess::makeExtractPath( model._sourcePath, "trim" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( taken, "hand" ).has_value() );
    const expected<uint32> refused = ModelMaterialExtract::extract( model._sourcePath );
    SW_REQUIRE_FALSE( refused.has_value() );
    SW_EXPECT_TRUE( refused.error().type() == Error::Type::AlreadyExists );
    SW_EXPECT_FALSE( FileUtil::exists( ModelMaterialExtractTestAccess::makeExtractPath( model._sourcePath, "metal" ) ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, model.readMeta()._listMaterialRemap.size() );
    string handText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( taken, handText ).has_value() );
    SW_EXPECT_EQUAL( string( "hand" ), handText );

    // 비우면 리맵이 없는 두 슬롯만 꺼낸다 — 리맵한 body 는 건너뛴다.
    SW_REQUIRE_TRUE( FileUtil::removeFile( taken ).has_value() );
    const expected<uint32> extracted = ModelMaterialExtract::extract( model._sourcePath );
    SW_REQUIRE_TRUE( extracted.has_value() );
    SW_EXPECT_EQUAL( uint32{ 2 }, *extracted );
    SW_EXPECT_FALSE( FileUtil::exists( ModelMaterialExtractTestAccess::makeExtractPath( model._sourcePath, "body" ) ) );
    const AssetMeta meta = model.readMeta();
    SW_REQUIRE_EQUAL( size_t{ 3 }, meta._listMaterialRemap.size() );
    SW_EXPECT_EQUAL( remap._material, meta._listMaterialRemap[0]._material );
}

SW_TEST_FILE_END()
