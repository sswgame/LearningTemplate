// 임포트 결과 공유 — 합치기 판단(내용 + 설정), 값 차이만 적기, 슬롯 왕복, 안 쓰는 파일 지우기, 결과 · 내용 주소 원본의 정체성.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Asset/ImportedAssetStore.h"
#include "Editor/Common/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Common/Asset/ModelImport/ModelImportMaterial.h"
#include "Editor/Common/Asset/Texture/TextureImportConfig.h"

#include "Engine/Content/AssetGUID.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialDef.h"
#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Serialization/Inherit/DataInheritance.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Common/Asset/EditorScratchDomain.h"
#include "Editor/Common/Asset/ModelImport/ModelImporter.h"

using namespace sw;
using namespace sw::editor;

namespace
{
    struct ImportedAssetStoreTestUtil
    {
        static constexpr const utf8* kTemplate = R"(<?xml version="1.0" encoding="utf-8"?>
<MaterialDef formatVersion="0" name="Template" shaderPath="engine/shaders/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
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
            for ( XMLNode item = root.findChild( "_properties" ).findChild( "item" ); item; item = item.findNextSibling( "item" ) )
            {
                if ( item.getAttributeText( "name" ) == "_roughness" )
                    item.setAttribute( "defaultValue", pRoughness );
                if ( item.getAttributeText( "name" ) == "_albedoMap" )
                    item.setAttribute( "assetPath", pAlbedo );
            }
            return document.saveToString();
        }
    };
} // namespace

/**
 * @brief [ImportedAssetStoreTest] 같은 바이트 + 같은 설정은 같은 키, 바이트나 설정이 다르면 다른 키다 — 설정이 다르면 지금 바이트가 같아도 다른 결과다
 */
SW_TEST_CASE( ImportedAssetStoreTest, KeyMixesBytesAndSettings )
{
    const string bytes = "clip bytes";
    const string same  = ImportedAssetStore::makeKey( bytes.data(), bytes.size(), "codec=acl" );
    SW_EXPECT_EQUAL( same, ImportedAssetStore::makeKey( bytes.data(), bytes.size(), "codec=acl" ) );
    SW_EXPECT_EQUAL( size_t{ 16 }, same.size() );
    SW_EXPECT_TRUE( same != ImportedAssetStore::makeKey( bytes.data(), bytes.size(), "codec=raw" ) );
    const string other = "clip bytez";
    SW_EXPECT_TRUE( same != ImportedAssetStore::makeKey( other.data(), other.size(), "codec=acl" ) );
    const string ab = "ab";
    const string a  = "a";
    SW_EXPECT_TRUE( ImportedAssetStore::makeKey( ab.data(), ab.size(), "c" ) != ImportedAssetStore::makeKey( a.data(), a.size(), "bc" ) );
}

/**
 * @brief [ImportedAssetStoreTest] 설정 없는 키는 바이트의 FNV-1a 64 값 그대로다. 커밋한 내용 주소 원본의 파일 이름이라 해시 식을 고쳐도 움직이면 안 된다
 * @details 음성 대조: 길이를 앞에 섞던 8b0cd317b3 의 식이면 이 값이 바뀌어 VRM 이미지 21 장이 새 이름으로 다시 뽑혔다.
 */
SW_TEST_CASE( ImportedAssetStoreTest, KeyWithoutSettingsIsTheCommittedContentName )
{
    const string bytes = "embedded png";
    SW_EXPECT_EQUAL( string( "6f4606d1812e98a4" ), ImportedAssetStore::makeKey( bytes.data(), bytes.size(), string_view{} ) );

    // 커밋한 원본 하나의 바이트가 제 파일 이름을 다시 낸다
    vector<uint8> committed;
    SW_REQUIRE_TRUE( AssetIO::readBinaryAsset( AssetID{ "raw/game/testbed/textures/_shared/vrm_character_textures/14e2857fcdbad500.png" }, ByteRange::whole(), committed ) );
    SW_EXPECT_EQUAL( string( "14e2857fcdbad500" ), ImportedAssetStore::makeKey( committed.data(), committed.size(), string_view{} ) );
}

/**
 * @brief [ImportedAssetStoreTest] 클립 설정 글은 클립 바이트를 정하는 칸만 본다 — LOD · 재질 칸이 달라도 같고, 정밀도가 다르면 다르다(KayKit 몸 규칙 둘이 클립을 나눠 쓴다)
 */
SW_TEST_CASE( ImportedAssetStoreTest, ClipSettingsTextIgnoresOtherRuleProperties )
{
    ModelImportRule first;
    ModelImportRule second;
    second._bImportMaterials = SW_FALSE;
    second._listClipName.push_back( "idle" );
    SW_EXPECT_EQUAL( first.makeClipParamsText(), second.makeClipParamsText() );
    second._animationPrecision = first._animationPrecision * 2.0f + 1.0f;
    SW_EXPECT_TRUE( first.makeClipParamsText() != second.makeClipParamsText() );
}

/**
 * @brief [ImportedAssetStoreTest] 같은 키를 두 번 써도 한 벌이고, 같은 이름에 다른 바이트면 덮어쓰지 않고 실패한다(다른 모델이 쓰는 파일이다)
 */
SW_TEST_CASE( ImportedAssetStoreTest, WriteIfAbsentSharesAndRefusesOtherBytes )
{
    const AbsolutePath root = test::makeScratchPath( "ImportedAssetStore" );
    const AbsolutePath path = ImportedAssetStore::makeStorePath( root, "clips", "aaaa", ".animclip" );
    SW_EXPECT_TRUE( StringUtil::endsWith( path.str(), "/_store/clips/aaaa.animclip" ) );
    const string bytes = "first";
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( path, bytes.data(), bytes.size() ) );
    SW_EXPECT_TRUE( ImportedAssetStore::writeIfAbsent( path, bytes.data(), bytes.size() ) );
    const string other = "other";
    SW_EXPECT_LOG( "ImportedAssetStore.ContentMismatch" );
    SW_EXPECT_FALSE( ImportedAssetStore::writeIfAbsent( path, other.data(), other.size() ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_EQUAL( bytes, text );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ImportedAssetStoreTest] 도메인은 원본 `Content_Raw/<x>/models/…` 의 `<x>` 를 파생 뿌리(`Derived/Imported/<x>`)에서 가리킨다. 임포트는 자기 도메인(팩)의 저장소에만 쓴다
 */
SW_TEST_CASE( ImportedAssetStoreTest, DomainFolderIsBeforeRawFolder )
{
    const AbsolutePath contentRoot = test::makeScratchPath( "ImportedAssetStoreDomain" ).join( constant::path::kContentFolder );
    const AbsolutePath sourceRoot  = AssetIdentityRules::makeImportSourceRoot( contentRoot );
    SW_EXPECT_TRUE( ImportedAssetStore::findDomainFolder( contentRoot, sourceRoot.join( "game/hub/models/a/b.glb" ) ) == AssetPaths::joinContentPath( contentRoot, "imported/game/hub" ) );
    SW_EXPECT_TRUE( ImportedAssetStore::findDomainFolder( contentRoot, sourceRoot.join( "game/hub/other/b.glb" ) ).empty() );
    SW_EXPECT_TRUE( ImportedAssetStore::findDomainFolder( contentRoot, contentRoot.join( "game/hub/models/a/b.glb" ) ).empty() ); // 사람이 적는 트리는 원본 자리가 아니다
    // 저장소 판정은 파생 뿌리의 저장소 폴더다 — 꺼낸 이미지의 산출물(`textures/_shared`)은 저장소가 아니다
    SW_EXPECT_TRUE( ImportedAssetStore::isStoreID( "imported/game/x/_store/clips/a.animclip" ) );
    SW_EXPECT_FALSE( ImportedAssetStore::isStoreID( "imported/game/x/textures/_shared/rule/a.dds" ) );
    SW_EXPECT_FALSE( ImportedAssetStore::isStoreID( "game/x/_store/clips/a.animclip" ) );
}

/**
 * @brief [ImportedAssetStoreTest] 값이 같으면 이름이 달라도 한 키, 값이 다르면 다른 키다. 적는 것은 견본과 다른 칸뿐이다(형식 · 표시 이름 · 셰이더는 부모 것)
 */
SW_TEST_CASE( ImportedAssetStoreTest, SharedMaterialKeepsOnlyDifferencesAndIgnoresName )
{
    using Util = ImportedAssetStoreTestUtil;
    ModelImportMaterial::SharedMaterialText first;
    ModelImportMaterial::SharedMaterialText renamed;
    ModelImportMaterial::SharedMaterialText otherValue;
    ModelImportMaterial::SharedMaterialText otherTexture;
    const string                            parent = "engine/materials/pbrmaterial.material";
    SW_REQUIRE_TRUE( ModelImportMaterial::makeSharedMaterialText( Util::makeFull( "mi_trim", "0.5", "common/textures/a.dds" ), Util::kTemplate, parent, first ) );
    SW_REQUIRE_TRUE( ModelImportMaterial::makeSharedMaterialText( Util::makeFull( "mi_other", "0.5", "common/textures/a.dds" ), Util::kTemplate, parent, renamed ) );
    SW_REQUIRE_TRUE( ModelImportMaterial::makeSharedMaterialText( Util::makeFull( "mi_trim", "0.25", "common/textures/a.dds" ), Util::kTemplate, parent, otherValue ) );
    SW_REQUIRE_TRUE( ModelImportMaterial::makeSharedMaterialText( Util::makeFull( "mi_trim", "0.5", "common/textures/b.dds" ), Util::kTemplate, parent, otherTexture ) );
    SW_EXPECT_EQUAL( first._key, renamed._key );
    SW_EXPECT_EQUAL( first._text, renamed._text );
    SW_EXPECT_TRUE( first._key != otherValue._key );
    SW_EXPECT_TRUE( first._key != otherTexture._key );

    SW_EXPECT_TRUE( StringUtil::contains( first._text, "defaultValue=\"0.5\"" ) );
    SW_EXPECT_TRUE( StringUtil::contains( first._text, "assetPath=\"common/textures/a.dds\"" ) );
    SW_EXPECT_FALSE( StringUtil::contains( first._text, "displayName" ) );
    SW_EXPECT_FALSE( StringUtil::contains( first._text, "shaderPath" ) );
    SW_EXPECT_FALSE( StringUtil::contains( first._text, "_color" ) );
    SW_EXPECT_FALSE( StringUtil::contains( first._text, "_permutations" ) );
    SW_EXPECT_EQUAL( parent, DataInheritance::findBasePath( first._text ) );
}

/**
 * @brief [ImportedAssetStoreTest] 슬롯 → 공유 → 견본을 펼치면 채운 값 그대로다. 두 슬롯이 같은 공유 파일을 가리켜도 인스턴스 값은 인스턴스 것이라 섞이지 않는다
 */
SW_TEST_CASE( ImportedAssetStoreTest, SlotRoundTripsAndInstanceValuesDoNotMix )
{
    using Util = ImportedAssetStoreTestUtil;
    const test::EditorScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "template.material" ), Util::kTemplate ).has_value() );
    const string                            templateID = test::EditorScratchDomain::makeID( "template.material" );
    ModelImportMaterial::SharedMaterialText shared;
    SW_REQUIRE_TRUE( ModelImportMaterial::makeSharedMaterialText( Util::makeFull( "slot_a", "0.5", "common/textures/a.dds" ), Util::kTemplate, templateID, shared ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "shared.material" ), shared._text ).has_value() );
    const string sharedID = test::EditorScratchDomain::makeID( "shared.material" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "slot_a.material" ), ModelImportMaterial::makeSlotMaterialText( "slot_a", sharedID ) ).has_value() );

    shared_ptr<Material> material = Material::create();
    SW_REQUIRE_TRUE( material->loadFromAsset( AssetID{ test::EditorScratchDomain::makeID( "slot_a.material" ) } ) );
    SW_EXPECT_EQUAL( string( "slot_a" ), material->getName() );
    SW_EXPECT_EQUAL( string( "engine/shaders/pbr_lit.hlsl" ), material->getShaderPath() );
    const MaterialProperty* pRoughness = material->findProperty( hashed_string( "_roughness" ) );
    const MaterialProperty* pAlbedo    = material->findProperty( hashed_string( "_albedoMap" ) );
    const MaterialProperty* pColor     = material->findProperty( hashed_string( "_color" ) );
    SW_REQUIRE_TRUE( pRoughness != nullptr && pAlbedo != nullptr && pColor != nullptr );
    SW_EXPECT_EQUAL( string( "0.5" ), pRoughness->_defaultValue );
    SW_EXPECT_EQUAL( string( "common/textures/a.dds" ), pAlbedo->_assetPath );
    SW_EXPECT_EQUAL( string( "Base Color" ), pColor->_displayName );
    SW_EXPECT_TRUE( pColor->_shaderType == MaterialPropertyKind::Float4 ); // 파일에 적지 않은 칸 형식

    // 인스턴스 값은 부모(공유 머티리얼)를 고치지 않는다.
    shared_ptr<MaterialInstance> first  = MaterialInstance::create( material.get() );
    shared_ptr<MaterialInstance> second = MaterialInstance::create( material.get() );
    SW_REQUIRE_TRUE( first->setParameter( hashed_string( "_roughness" ), "0.125" ) );
    SW_EXPECT_EQUAL( string( "0.5" ), material->findProperty( hashed_string( "_roughness" ) )->_defaultValue );
    string firstValue;
    string secondValue;
    SW_REQUIRE_TRUE( first->getParameter( hashed_string( "_roughness" ), firstValue ) );
    SW_REQUIRE_TRUE( second->getParameter( hashed_string( "_roughness" ), secondValue ) );
    SW_EXPECT_EQUAL( string( "0.125" ), firstValue );
    SW_EXPECT_EQUAL( string( "0.5" ), secondValue );
}

/**
 * @brief [ImportedAssetStoreTest] 원본 `.meta` 의 머티리얼 리맵(`_listMaterialRemap`)에 오른 슬롯은 손 머티리얼(GUID 참조)을 가리키고, 나머지 슬롯은 만든 공유 머티리얼을 가리킨다
 * @details 유니티 ModelImporter 의 externalObjects 자리다.
 */
SW_TEST_CASE( ImportedAssetStoreTest, MaterialRemapPointsTheSlotAtTheHandMaterial )
{
    using Util                    = ImportedAssetStoreTestUtil;
    const AbsolutePath& scratch   = AssetPaths::getScratchFolderPath();
    const AbsolutePath sourcePath = scratch.join( "raw/remapstore/models/crate.glb" );
    const AbsolutePath sideFolder = scratch.join( "imported/remapstore/models/crate" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sourcePath, "glb" ).has_value() );
    AssetMaterialRemap remap;
    remap._slot     = "body";
    remap._material = AssetIndex::makeReferenceText( AssetGUID::create() );
    SW_REQUIRE_TRUE( AssetMeta::saveBeside( sourcePath, AssetGUID::create(), {}, { remap } ) );

    const AssetPaths& assetPaths = editor::getSubsystem<AssetPaths>();
    const string      parent     = "engine/materials/pbrmaterial.material";
    SW_REQUIRE_TRUE( ModelImportMaterial::writeSharedMaterial( assetPaths, Util::makeFull( "body", "0.5", "common/textures/a.dds" ), Util::kTemplate, parent, "body", sourcePath, sideFolder ) );
    SW_REQUIRE_TRUE( ModelImportMaterial::writeSharedMaterial( assetPaths, Util::makeFull( "trim", "0.5", "common/textures/a.dds" ), Util::kTemplate, parent, "trim", sourcePath, sideFolder ) );
    SW_EXPECT_EQUAL( remap._material, ModelImportMaterial::findSharedMaterial( sideFolder, "body" ) );
    SW_EXPECT_TRUE( ImportedAssetStore::isStoreID( ModelImportMaterial::findSharedMaterial( sideFolder, "trim" ) ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( scratch.join( "raw/remapstore" ) ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( scratch.join( "imported/remapstore" ) ).has_value() );
}

/**
 * @brief [ImportedAssetStoreTest] 글에서 저장소 id 를 찾아 디스크 경로로 풀고(결과 목록), 가리키는 파일이 사라지면 결과가 다 서지 않은 것이다(결과 해시 0)
 */
SW_TEST_CASE( ImportedAssetStoreTest, ReferencesResolveAndMissingOnesMeanNoResult )
{
    const AbsolutePath root = test::makeScratchPath( "ImportedAssetStoreRefs" ).join( constant::path::kContentFolder );
    vector<string>     listReference;
    const string       text = R"(<clip name="a" path="imported/common/_store/clips/aaaa.animclip"/><clip name="b" path="imported/common/_store/clips/bbbb.animclip"/><x y="imported/common/models/other.mesh"/>)";
    ImportedAssetStore::collectReferences( text, listReference );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listReference.size() );
    SW_EXPECT_EQUAL( string( "imported/common/_store/clips/bbbb.animclip" ), listReference[1] );

    const AbsolutePath one     = AssetPaths::joinContentPath( root, "imported/common/_store/clips/aaaa.animclip" );
    const AbsolutePath two     = AssetPaths::joinContentPath( root, "imported/common/_store/clips/bbbb.animclip" );
    const AbsolutePath mesh    = AssetPaths::joinContentPath( root, "imported/common/models/knight.mesh" );
    const string       content = "bytes";
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( one, content.data(), content.size() ) );
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( two, content.data(), content.size() ) );
    vector<AbsolutePath> listShared;
    ImportedAssetStore::collectReferencedFiles( mesh, text, listShared );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listShared.size() );
    SW_EXPECT_TRUE( listShared[0] == one );
    SW_EXPECT_TRUE( listShared[1] == two );
    SW_EXPECT_TRUE( ImportedAssetStore::hasReferencedOutputs( mesh, text ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( two ).has_value() );
    SW_EXPECT_FALSE( ImportedAssetStore::hasReferencedOutputs( mesh, text ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [ImportedAssetStoreTest] 공유 머티리얼이 가리키는 꺼낸 이미지 원본(`Content_Raw/<x>/textures/_shared/…`)이 없으면 결과 해시가 0(결과 없음)이라 모델을 다시 임포트한다.
 *        손으로 둔 텍스처는 이 임포트의 결과가 아니라 보지 않는다
 * @details 음성 대조: 0 을 내지 않으면 해시 식이 잠깐 바뀐 판이 꺼낸 이미지를 손으로 치운 뒤에도 VRM 스탬프가 맞아, 남은 공유 머티리얼이 없는 DDS 를 가리켜 쿠킹이 졌다(2026-11-30).
 */
SW_TEST_CASE( ImportedAssetStoreTest, MissingExtractedImageMeansNoResult )
{
    const AbsolutePath root     = test::makeScratchPath( "ImportedAssetStoreImages" ).join( constant::path::kContentFolder );
    const AbsolutePath shared   = AssetPaths::joinContentPath( root, "imported/game/x/_store/materials/aaaa.material" );
    const AbsolutePath image    = AssetIdentityRules::makeImportSourceRoot( root ).join( "game/x/textures/_shared/rule/1111.png" );
    const AbsolutePath mesh     = AssetPaths::joinContentPath( root, "imported/game/x/models/unit.mesh" );
    const string       slotText = R"(<MaterialDef name="body" _base="imported/game/x/_store/materials/aaaa.material"/>)";
    SW_REQUIRE_TRUE( FileUtil::writeFile( shared, R"(<MaterialDef><_properties><item assetPath="imported/game/x/textures/_shared/rule/1111.dds" name="_baseColorMap"/>)"
                                                  R"(<item assetPath="imported/game/x/textures/hand.dds" name="_matcapMap"/></_properties></MaterialDef>)" )
                         .has_value() );
    const string bytes = "png";
    SW_REQUIRE_TRUE( FileUtil::writeFile( image, bytes ).has_value() );

    SW_EXPECT_TRUE( ImportedAssetStore::hasReferencedOutputs( mesh, slotText ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( image ).has_value() );
    SW_EXPECT_FALSE( ImportedAssetStore::hasReferencedOutputs( mesh, slotText ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [ImportedAssetStoreTest] 전체 임포트 뒤 가리키는 결과가 없는 공유 파일만 지운다
 */
SW_TEST_CASE( ImportedAssetStoreTest, RemovesOnlyUnreferencedFiles )
{
    const AbsolutePath root    = test::makeScratchPath( "ImportedAssetStoreClean" );
    const AbsolutePath kept    = root.join( "common/_store/clips/aaaa.animclip" );
    const AbsolutePath stale   = root.join( "common/_store/clips/bbbb.animclip" );
    const string       content = "bytes";
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( kept, content.data(), content.size() ) );
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( stale, content.data(), content.size() ) );
    const AbsolutePath setPath = root.join( "common/models/knight/knight.animset.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( setPath, R"(<AnimationSet formatVersion="0"><clip name="a" path="imported/common/_store/clips/aaaa.animclip"/></AnimationSet>)" ).has_value() );

    vector<string> listProblem;
    SW_EXPECT_EQUAL( uint32{ 1 }, ImportedAssetStore::removeUnreferenced( vector<AbsolutePath>{ root.join( "common" ) }, listProblem ) );
    SW_EXPECT_TRUE( listProblem.empty() );
    SW_EXPECT_TRUE( FileUtil::exists( kept ) );
    SW_EXPECT_FALSE( FileUtil::exists( stale ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [ImportedAssetStoreTest] 모델 원본이 하나도 없는 도메인의 저장소도 도메인 나열에 들어 전체 임포트가 거둔다. 범위 임포트처럼 도메인 하나만 넘기면 다른 도메인은 그대로다
 * @details 음성 대조: 원본에서 도메인을 찾던 때 `game/gone` 처럼 모델 원본을 모두 지운 팩의 저장소는 끝까지 남았다. 팩은 파생 뿌리에서 나열해 콘텐츠에서 지운 팩도 거둔다.
 */
SW_TEST_CASE( ImportedAssetStoreTest, StoresOfDomainsWithoutSourcesAreSwept )
{
    const AbsolutePath root    = test::makeScratchPath( "ImportedAssetStoreDomains" ).join( constant::path::kContentFolder );
    const AbsolutePath derived = AssetPaths::joinContentPath( root, AssetPaths::kImportedDomain );
    const AbsolutePath common  = derived.join( "common/_store/clips/aaaa.animclip" );
    const AbsolutePath gone    = derived.join( "game/gone/_store/clips/bbbb.animclip" );
    const string       content = "bytes";
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( common, content.data(), content.size() ) );
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( gone, content.data(), content.size() ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( derived.join( "game/kept/maps/a.txt" ), "no store" ).has_value() );

    vector<string> listProblem;
    SW_EXPECT_EQUAL( uint32{ 1 }, ImportedAssetStore::removeUnreferenced( vector<AbsolutePath>{ derived.join( "game/gone" ) }, listProblem ) ); // 범위 임포트 — 그 도메인만
    SW_EXPECT_TRUE( FileUtil::exists( common ) );
    SW_EXPECT_FALSE( FileUtil::exists( gone ) );

    vector<AbsolutePath> listDomain;
    SW_REQUIRE_TRUE( ImportedAssetStore::collectDomainFolders( root, listDomain ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDomain.size() ); // 저장소가 있는 도메인만(`game/kept` 는 없다)
    SW_EXPECT_EQUAL( uint32{ 1 }, ImportedAssetStore::removeUnreferenced( listDomain, listProblem ) );
    SW_EXPECT_FALSE( FileUtil::exists( common ) );
    SW_EXPECT_TRUE( listProblem.empty() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [ImportedAssetStoreTest] 게임 팩 소유자 폴더(파생 뿌리의 `game/<팩>/<미니게임>/_store`)의 저장소도 도메인 나열에 들어 전체 임포트가 거둔다
 * @details 음성 대조: 팩 뿌리만 보던 때 `findDomainFolder` 가 소유자 폴더에 만든 저장소는 나열에 없어 고아가 쌓였다.
 */
SW_TEST_CASE( ImportedAssetStoreTest, StoresOfOwnerFoldersAreSwept )
{
    const AbsolutePath root    = test::makeScratchPath( "ImportedAssetStoreOwners" ).join( constant::path::kContentFolder );
    const AbsolutePath derived = AssetPaths::joinContentPath( root, AssetPaths::kImportedDomain );
    const AbsolutePath owned   = derived.join( "game/pack/arena/_store/clips/aaaa.animclip" );
    const string       content = "bytes";
    SW_REQUIRE_TRUE( ImportedAssetStore::writeIfAbsent( owned, content.data(), content.size() ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( derived.join( "game/pack/maps/a.txt" ), "no store" ).has_value() );
    SW_EXPECT_TRUE( ImportedAssetStore::findDomainFolder( root, AssetIdentityRules::makeImportSourceRoot( root ).join( "game/pack/arena/models/a.glb" ) ) == derived.join( "game/pack/arena" ) ); // 임포트가 쓰는 자리

    vector<AbsolutePath> listDomain;
    SW_REQUIRE_TRUE( ImportedAssetStore::collectDomainFolders( root, listDomain ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDomain.size() ); // 팩 뿌리(`game/pack`)와 `maps` 는 저장소가 없다
    SW_EXPECT_TRUE( listDomain[0] == derived.join( "game/pack/arena" ) );
    vector<string> listProblem;
    SW_EXPECT_EQUAL( uint32{ 1 }, ImportedAssetStore::removeUnreferenced( listDomain, listProblem ) );
    SW_EXPECT_FALSE( FileUtil::exists( owned ) );
    SW_EXPECT_TRUE( listProblem.empty() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [ImportedAssetStoreTest] 공유 텍스처 원본은 폴더에 적힌 규칙으로 임포트한다 — 설정이 다르면 다른 폴더(다른 원본)이고, 패턴은 보지 않으며, 설정에서 사라진 규칙은 오류다
 */
SW_TEST_CASE( ImportedAssetStoreTest, SharedTextureSourceUsesRuleInItsFolder )
{
    TextureImportConfig config;
    SW_REQUIRE_TRUE( config.load( R"({
        "rules": [ { "name": "Normal_Maps", "format": "BC5", "sRGB": false, "filter": { "includePatterns": ["*_normal.*"] } },
                   { "name": "Vrm_Character", "format": "BC3", "filter": { "includePatterns": ["**/textures/avatar/**"] } } ]
    })",
                                  SerializeFormat::JSON ) );
    const AbsolutePath domain     = AssetIdentityRules::makeImportSourceRoot( test::makeScratchPath( "SharedTextureSource" ).join( constant::path::kContentFolder ) ).join( "game/x" );
    const string       normalPath = TextureImportConfig::makeSharedSourcePath( domain, "Normal_Maps", "aaaa", ".png" ).str();
    const string       colorPath  = TextureImportConfig::makeSharedSourcePath( domain, "Vrm_Character", "aaaa", ".png" ).str();
    SW_EXPECT_TRUE( StringUtil::endsWith( normalPath, "Content_Raw/game/x/textures/_shared/normal_maps/aaaa.png" ) );
    SW_EXPECT_TRUE( normalPath != colorPath );
    SW_EXPECT_EQUAL( string( "normal_maps" ), TextureImportConfig::findSharedRuleName( normalPath ) );
    SW_EXPECT_TRUE( TextureImportConfig::findSharedRuleName( "raw/game/x/textures/avatar/a.png" ).empty() );

    const TextureImportRuleMatch normal = config.findMatchingRule( normalPath );
    SW_EXPECT_TRUE( normal._bMatched );
    SW_EXPECT_TRUE( normal._rule._format == TextureImportFormat::BC5 );
    const TextureImportRuleMatch color = config.findMatchingRule( colorPath );
    SW_EXPECT_TRUE( color._rule._format == TextureImportFormat::BC3 );
    const TextureImportRuleMatch none = config.findMatchingRule( TextureImportConfig::makeSharedSourcePath( domain, {}, "aaaa", ".png" ).str() );
    SW_EXPECT_FALSE( none._bMatched ); // 설정 파일이 없을 때 고른 기본 규칙
    SW_EXPECT_FALSE( none.hasError() );
    SW_EXPECT_TRUE( config.findMatchingRule( TextureImportConfig::makeSharedSourcePath( domain, "gone", "aaaa", ".png" ).str() ).hasError() );
}

/**
 * @brief [ImportedAssetStoreTest] 임포트 결과 글은 정체성 머리를 들지 않고(GUID 는 원본에서 나온다), 원본 폴더의 내용 주소 파일은 경로에서 나온 `.meta` 를 함께 쓴다
 */
SW_TEST_CASE( ImportedAssetStoreTest, ResultsCarryNoIdentityAndContentAddressedSourcesGetOne )
{
    const test::EditorScratchDomain domain;
    const AssetPaths&               assetPaths   = editor::getSubsystem<AssetPaths>();
    const AbsolutePath              skeletonPath = domain.makeDiskPath( "models/knight/knight.skeleton.xml" );
    SW_REQUIRE_TRUE( ImportedAssetStore::writeResultText( skeletonPath, R"(<Skeleton formatVersion="0"/>)" ) );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( skeletonPath, text ).has_value() );
    SW_EXPECT_TRUE( AssetGUIDHeader::read( text )._state == AssetGUIDHeaderState::Missing );

    const AbsolutePath  imagePath = domain.makeDiskPath( "textures/_shared/albedo/00ff00ff00ff00ff.png" );
    const vector<uint8> bytes{ 1, 2, 3 };
    SW_REQUIRE_TRUE( ImportedAssetStore::writeSourceIfAbsent( assetPaths, imagePath, bytes.data(), bytes.size() ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( imagePath ), text ).has_value() );
    AssetMeta                 meta;
    const optional<AssetGUID> guid = meta.parseXML( text, "00ff00ff00ff00ff.png.meta" );
    SW_REQUIRE_TRUE( guid.has_value() );
    SW_EXPECT_TRUE( *guid == AssetGUID::fromName( assetPaths.toAssetID( imagePath ) ) );

    // 이미 있는 서술은 그대로다 — 다시 임포트해도 정체성이 바뀌지 않는다.
    const string kept = AssetMeta::makeText( "00ff00ff00ff00ff.png", AssetGUID::create() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( AssetMeta::makePath( imagePath ), kept ).has_value() );
    SW_REQUIRE_TRUE( ImportedAssetStore::writeSourceIfAbsent( assetPaths, imagePath, bytes.data(), bytes.size() ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( AssetMeta::makePath( imagePath ), text ).has_value() );
    SW_EXPECT_EQUAL( kept, text );
}
