// BuiltinAssetTypesTest: 코어 애셋 종류의 등록 줄: 경로 → 종류 판정, 끌어 놓기 · 미리보기 동작, 다시 읽는 길, 새 에셋 틀이 자기 종류로 돌아오는지(썸네일 그리기는 뷰라 뺀다, nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 기동 설정(`EngineDefaultAssetsSubsystem`)을 엔진 범위에서 직접 읽는다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetImportRules.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Asset/LipSyncImporter.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Rendering/Visual/2D/Sprite/SpriteClipAsset.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBuiltinAssetTypeActions )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct BuiltinAssetTypesTestUtil
    {
        static string findID( string_view path ) { return string( EditorAssetTypeRegistry::findType( path ).getID() ); }
    };
} // namespace

/** @brief [BuiltinAssetTypesTest] 경로의 접미사 · 자리가 종류 하나로 풀린다 — 원본과 산출물은 같은 종류이고 쿠킹 산출물 · 모르는 확장자는 그 종류가 아니다 */
SW_TEST_CASE( BuiltinAssetTypesTest, PathsResolveToOneType )
{
    using Util = BuiltinAssetTypesTestUtil;
    SW_EXPECT_EQUAL( string( "Material" ), Util::findID( "game/a/rock.material" ) );
    SW_EXPECT_EQUAL( string( "Prefab" ), Util::findID( "common/prefabs/props/bow.prefab.xml" ) );
    SW_EXPECT_EQUAL( string( "Scene" ), Util::findID( "game/maps/hub/hub.scene.xml" ) );
    SW_EXPECT_EQUAL( string( "Shader" ), Util::findID( "engine/shaders/surface/pbr_lit.hlsl" ) );
    SW_EXPECT_EQUAL( string( "Shader" ), Util::findID( "engine/shaders/common/common.hlsli" ) );
    SW_EXPECT_EQUAL( string( "Shader" ), Util::findID( "engine/shaders/shared/binding/binding_slots.h" ) );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findType( "common/docs/notes.h" ).isUnknown() ); // 폴더가 셰이더를 가린다
    SW_EXPECT_EQUAL( string( "Audio" ), Util::findID( "common/sounds/hit.ogg" ) );
    SW_EXPECT_EQUAL( Util::findID( "common/models/rock.mesh" ), Util::findID( "raw/common/models/rock.glb" ) );
    SW_EXPECT_EQUAL( Util::findID( "common/textures/rock.dds" ), Util::findID( "raw/common/textures/rock.png" ) );
    SW_EXPECT_FALSE( Util::findID( "common/textures/rock.dds" ).empty() );
    SW_EXPECT_FALSE( Util::findID( "game/a/rock.materialgraph.xml" ) == Util::findID( "game/a/rock.material" ) );
    SW_EXPECT_FALSE( Util::findID( "common/prefabs/bow.prefab.bin" ) == string( "Prefab" ) );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findType( "common/a.no_such_extension" ).isUnknown() );
}

/**
 * @brief [BuiltinAssetTypesTest] 원본 폴더의 아틀라스 정의는 `.xml` 데이터(Catchall)보다 먼저 메시로 풀리고 임포터로 다시 읽는다. 폴더 밖의 같은 접미사는 데이터로 남고, 옆 폴더의 아틀라스 DDS 는 텍스처다
 */
SW_TEST_CASE( BuiltinAssetTypesTest, OutfitAtlasDefsBeatTheDataRuleOnlyUnderTheirFolder )
{
    using Util          = BuiltinAssetTypesTestUtil;
    const string meshID = Util::findID( "common/models/rock.mesh" );
    SW_EXPECT_EQUAL( meshID, Util::findID( "raw/game/x/outfit_atlases/knight.outfitatlas.xml" ) );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findReloadRoute( "raw/game/x/outfit_atlases/knight.outfitatlas.xml" )._pfnImportBatch != nullptr );
    SW_EXPECT_EQUAL( Util::findID( "game/x/data/knight.xml" ), Util::findID( "game/x/data/knight.outfitatlas.xml" ) );
    SW_EXPECT_FALSE( Util::findID( "game/x/data/knight.outfitatlas.xml" ) == meshID );
    SW_EXPECT_EQUAL( Util::findID( "common/textures/rock.dds" ), Util::findID( "game/x/outfit_atlases/knight/basecolor.dds" ) );
}

/** @brief [BuiltinAssetTypesTest] `voice/` 의 음성은 오디오 종류로 남고 트랙 임포터가 다시 굽는다. 폴더 밖의 같은 소리는 임포터가 없다 */
SW_TEST_CASE( BuiltinAssetTypesTest, VoiceSourcesRebakeTheirVisemeTrack )
{
    using Util = BuiltinAssetTypesTestUtil;
    SW_EXPECT_EQUAL( string( "Audio" ), Util::findID( "common/voice/greet.wav" ) );
    SW_EXPECT_EQUAL( string( "Audio" ), Util::findID( "game/x/voice/lines/greet.ogg" ) );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findReloadRoute( "common/voice/greet.wav" )._pfnImportBatch == &LipSyncImporter::importChangedSources );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findReloadRoute( "game/x/voice/lines/greet.ogg" )._pfnImportBatch == &LipSyncImporter::importChangedSources );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findReloadRoute( "common/sounds/hit.ogg" )._pfnImportBatch == nullptr );
    SW_EXPECT_FALSE( LipSyncImporter::isRawVoicePath( "common/sounds/voice.wav" ) );
}

/** @brief [BuiltinAssetTypesTest] 프리팹 · 메시 · 텍스처는 뷰포트에 놓이고 씬 · 머티리얼은 놓이지 않으며, 텍스처 미리보기는 임포트한 DDS 다 */
SW_TEST_CASE( BuiltinAssetTypesTest, ActionsFollowTheType )
{
    for ( const string_view path : { string_view{ "common/prefabs/bow.prefab.xml" }, string_view{ "common/models/rock.mesh" }, string_view{ "common/textures/rock.dds" } } )
    {
        const IEditorAssetTypeActions* pActions = EditorAssetTypeRegistry::findActionsForPath( path );
        SW_REQUIRE_NOT_NULL( pActions );
        SW_EXPECT_TRUE( pActions->canPlaceInViewport() );
    }
    for ( const string_view path : { string_view{ "game/maps/hub/hub.scene.xml" }, string_view{ "game/a/rock.material" } } )
    {
        const IEditorAssetTypeActions* pActions = EditorAssetTypeRegistry::findActionsForPath( path );
        SW_REQUIRE_NOT_NULL( pActions );
        SW_EXPECT_FALSE( pActions->canPlaceInViewport() );
    }
    const IEditorAssetTypeActions* pTexture = EditorAssetTypeRegistry::findActionsForPath( "raw/common/textures/rock.png" );
    SW_REQUIRE_NOT_NULL( pTexture );
    const EditorAssetIndex noIndex; // 텍스처는 자기 그림이라 색인을 보지 않는다
    SW_EXPECT_EQUAL( string( "common/textures/rock.dds" ), pTexture->findImagePreviewPath( "common/textures/rock.dds", noIndex ) );
    SW_EXPECT_TRUE( StringUtil::endsWith( pTexture->findImagePreviewPath( "raw/common/textures/rock.png", noIndex ), ".dds" ) );
    SW_EXPECT_FALSE( pTexture->isImagePreviewRound() );
}

/** @brief [BuiltinAssetTypesTest] 렌더 썸네일은 머티리얼 · 임포트한 메시 · 프리팹만 받는다. 메시의 원본(`.glb`)과 텍스처 · 씬은 렌더하지 않는다 */
SW_TEST_CASE( BuiltinAssetTypesTest, RenderedThumbnailSubjectFollowsTheType )
{
    const auto findSubject = []( string_view path )
    {
        const IEditorAssetTypeActions* pActions = EditorAssetTypeRegistry::findActionsForPath( path );
        return pActions != nullptr ? pActions->findThumbnailSubject( path ) : EditorThumbnailSubject::None;
    };
    SW_EXPECT_TRUE( findSubject( "game/a/rock.material" ) == EditorThumbnailSubject::Material );
    SW_EXPECT_TRUE( findSubject( "common/models/rock.mesh" ) == EditorThumbnailSubject::Mesh );
    SW_EXPECT_TRUE( findSubject( "common/prefabs/bow.prefab.xml" ) == EditorThumbnailSubject::Prefab );
    SW_EXPECT_TRUE( findSubject( "raw/common/models/rock.glb" ) == EditorThumbnailSubject::None );
    SW_EXPECT_TRUE( findSubject( "common/textures/rock.dds" ) == EditorThumbnailSubject::None );
    SW_EXPECT_TRUE( findSubject( "game/maps/hub/hub.scene.xml" ) == EditorThumbnailSubject::None );
}

/**
 * @brief [BuiltinAssetTypesTest] 머티리얼 썸네일은 기본색 칸(`_albedoMap` · 툰 `_baseColorMap`)에 적은 텍스처다 — 파일 이름에 채널 낱말(metal · normal)이 있어도 고르고, 속성 차례를 가리지 않으며,
 *        제 파일에 그 칸이 없으면 `_base` 의 부모에서 찾는다. 다른 칸(ORM · 램프 · 디테일 알베도)뿐이거나 칸이 주석 안이거나 색인이 아직 없으면 고르지 않는다(종류 그림으로 넘어간다).
 *        스프라이트 클립은 칸 이름 없이 적은 시트를 고르되 공 모양이 아니다
 */
SW_TEST_CASE( BuiltinAssetTypesTest, ThumbnailImageComesFromTheColorSlotOfTheAsset )
{
    const AbsolutePath root  = sw::test::TestRunner::makeScratchPath( "thumbnail_image" );
    const auto         write = [&root]( string_view assetID, string_view text )
    { SW_EXPECT_TRUE( FileUtil::writeFile( AssetPaths::joinContentPath( root, assetID ), text ).has_value() ); };
    write( "game/a/textures/rock_orm.dds", "dds" );
    write( "game/a/textures/rock_base_color.dds", "dds" );
    write( "game/a/textures/rock_normal.dds", "dds" );
    write( "game/a/textures/hero_sheet.dds", "dds" );
    write( "game/a/rock.material",
           "<MaterialDef>\n  <item name=\"_ormMap\" assetPath=\"game/a/textures/rock_orm.dds\"/>\n  <item name=\"_albedoMap\" assetPath=\"game/a/textures/rock_base_color.dds\"/>\n</MaterialDef>\n" );
    write( "game/a/rock_wet.material", "<MaterialDef _base=\"game/a/rock.material\">\n  <item name=\"_normalMap\" assetPath=\"game/a/textures/rock_normal.dds\"/>\n</MaterialDef>\n" );
    write( "game/a/flat.material", "<MaterialDef>\n  <item name=\"_normalMap\" assetPath=\"game/a/textures/rock_normal.dds\"/>\n</MaterialDef>\n" );
    write( "game/a/textures/metal_can_diff.dds", "dds" );
    write( "game/a/textures/bark_normal_tree.dds", "dds" );
    write( "game/a/textures/ramp_color.dds", "dds" );
    write( "game/a/metal_can.material",
           "<MaterialDef>\n  <item name=\"_ormMap\" assetPath=\"game/a/textures/rock_orm.dds\"/>\n  <item name=\"_albedoMap\" assetPath=\"game/a/textures/metal_can_diff.dds\"/>\n</MaterialDef>\n" );
    write( "game/a/bark.material", "<MaterialDef>\n  <item assetPath=\"game/a/textures/bark_normal_tree.dds\" type=\"Texture2D\" name=\"_baseColorMap\"/>\n</MaterialDef>\n" );
    write( "game/a/ramp.material",
           "<MaterialDef>\n  <item name=\"_rampMap\" assetPath=\"game/a/textures/ramp_color.dds\"/>\n  <item name=\"_detailAlbedoMap\" assetPath=\"game/a/textures/rock_base_color.dds\"/>\n"
           "  <!-- <item name=\"_albedoMap\" assetPath=\"game/a/textures/rock_base_color.dds\"/> -->\n</MaterialDef>\n" );
    StringBuilder<constant::buffer::kMax256> clipID;
    clipID.appendFormat( "game/a/hero%#", SpriteClipAsset::kExtension );
    write( clipID.view(), "<SpriteClipAsset _atlasPath=\"game/a/textures/hero_sheet.dds\"/>\n" );

    EditorAssetIndexData data{};
    EditorAssetIndex::scan( root, {}, data, nullptr );
    EditorAssetIndex               index;
    const IEditorAssetTypeActions* pMaterial = EditorAssetTypeRegistry::findActionsForPath( "game/a/rock.material" );
    SW_REQUIRE_NOT_NULL( pMaterial );
    SW_EXPECT_TRUE( pMaterial->isImagePreviewRound() );
    SW_EXPECT_TRUE( pMaterial->findImagePreviewPath( "game/a/rock.material", index ).empty() ); // 색인이 아직 없다
    index.assign( std::move( data ) );
    SW_EXPECT_EQUAL( string( "game/a/textures/rock_base_color.dds" ), pMaterial->findImagePreviewPath( "game/a/rock.material", index ) );
    SW_EXPECT_EQUAL( string( "game/a/textures/rock_base_color.dds" ), pMaterial->findImagePreviewPath( "game/a/rock_wet.material", index ) ); // 부모의 알베도
    SW_EXPECT_TRUE( pMaterial->findImagePreviewPath( "game/a/flat.material", index ).empty() );                                               // 채널 맵뿐이다
    SW_EXPECT_EQUAL( string( "game/a/textures/metal_can_diff.dds" ), pMaterial->findImagePreviewPath( "game/a/metal_can.material", index ) );
    SW_EXPECT_EQUAL( string( "game/a/textures/bark_normal_tree.dds" ), pMaterial->findImagePreviewPath( "game/a/bark.material", index ) );
    SW_EXPECT_TRUE( pMaterial->findImagePreviewPath( "game/a/ramp.material", index ).empty() ); // 색 낱말이 든 이름이어도 기본색 칸이 아니다

    const IEditorAssetTypeActions* pClip = EditorAssetTypeRegistry::findActionsForPath( clipID.view() );
    SW_REQUIRE_NOT_NULL( pClip );
    SW_EXPECT_FALSE( pClip->isImagePreviewRound() );
    SW_EXPECT_EQUAL( string( "game/a/textures/hero_sheet.dds" ), pClip->findImagePreviewPath( clipID.view(), index ) );
}

/** @brief [BuiltinAssetTypesTest] 머티리얼은 제 캐시가 다시 읽고 참조하는 쪽도 다시 읽으며, 원본 이미지 · 모델은 임포터가 먼저 워커에서 돈다 */
SW_TEST_CASE( BuiltinAssetTypesTest, ReloadRoutesNameTheCacheAndImporter )
{
    const AssetReloadRoute material = EditorAssetTypeRegistry::findReloadRoute( "game/a/rock.material" );
    SW_REQUIRE_NOT_NULL( material._pCacheTypeName );
    SW_EXPECT_EQUAL( string( "Material" ), string( material._pCacheTypeName ) );
    SW_EXPECT_TRUE( material._pfnImportSource == nullptr );
    SW_EXPECT_TRUE( material._referenceUse == AssetReferenceUse::InlinedAtLoad );
    for ( const string_view path : { string_view{ "raw/common/textures/rock.png" }, string_view{ "raw/common/models/rock.glb" } } )
    {
        const AssetReloadRoute source = EditorAssetTypeRegistry::findReloadRoute( path );
        SW_EXPECT_TRUE( source._pfnImportSource == nullptr );
        SW_EXPECT_TRUE( source._pfnImportBatch != nullptr );
    }
}

/** @brief [BuiltinAssetTypesTest] 머티리얼 그래프의 입력(그래프 · 붙여 넣는 `.hlsli` · 팩 노드 선언)은 바뀌면 같은 재생성으로 다시 읽고, 손으로 쓴 `.hlsl` 은 감시 재생성이 없다(Ctrl+F8) */
SW_TEST_CASE( BuiltinAssetTypesTest, MaterialGraphInputsRegenerateOnChange )
{
    const AssetSourceImporterFunction pfnRefresh = EditorAssetTypeRegistry::findReloadRoute( "game/x/materials/rock.materialgraph.xml" )._pfnImportSource;
    SW_REQUIRE_TRUE( pfnRefresh != nullptr );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findReloadRoute( "game/x/shaders/custom/wave.hlsli" )._pfnImportSource == pfnRefresh );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findReloadRoute( "game/x/materials/testbed.matnodes.xml" )._pfnImportSource == pfnRefresh );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findReloadRoute( "engine/shaders/surface/pbr_lit.hlsl" )._pfnImportSource == nullptr );
}

/**
 * @brief [BuiltinAssetTypesTest] 임포트하는 원본의 확장자는 정체성 규칙(`Config/Dev/AssetIdentity.json`) 하나에서 온다 — 규칙의 모든 원본 확장자가 임포터를 가진 종류로 풀리고, 규칙 밖의 확장자는 아니다
 */
SW_TEST_CASE( BuiltinAssetTypesTest, ImportSourcesFollowTheIdentityRules )
{
    const AssetIdentityRules& rules = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getIdentityRules();
    for ( const AssetImportedFolder& imported : rules._listImportedFolder )
    {
        // 원본 도메인 줄의 원본은 `raw/common/<폴더>/…`, 팩에 담기는 원본(음성)은 콘텐츠 트리의 `common/voice/…` 다.
        StringBuilder<constant::buffer::kMax256> folder;
        folder.appendFormat( "common/%#", imported._folder );
        const string sourceFolder = imported._bPackedSource ? folder.toString() : AssetIdentityRules::makeImportSourceID( folder.view() );
        for ( const string& extension : imported._listSourceExtension )
        {
            StringBuilder<constant::buffer::kMax256> path;
            path.appendFormat( "%#/rock%#", sourceFolder, extension );
            // 팩에 담기는 원본(음성)도 바뀌면 산출물(비즘 트랙)을 다시 굽는다.
            SW_EXPECT_TRUE_MSG( EditorAssetTypeRegistry::findReloadRoute( path.view() )._pfnImportBatch != nullptr, path.c_str() );
            SW_EXPECT_TRUE( AssetImportRules{ rules }.isImportSource( imported._folder, path.view() ) );
        }
        SW_EXPECT_FALSE( AssetImportRules{ rules }.isImportSource( imported._folder, "common/rock.stamp" ) );
    }
    // 스프라이트 시트는 텍스처의 원본(HDR 빼고)과 임포트한 텍스처다.
    const EditorAssetType sprite{ SpriteClipAsset::kAssetType };
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::matches( sprite, "raw/common/textures/hero.png" ) );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::matches( sprite, "raw/common/textures/hero.bmp" ) );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::matches( sprite, "common/textures/hero.dds" ) );
    SW_EXPECT_FALSE( EditorAssetTypeRegistry::matches( sprite, "raw/common/textures/sky.hdr" ) );
}

/** @brief [BuiltinAssetTypesTest] 이미지는 텍스처 창이 연다. 같은 `.png` 라도 창이 없는 높이장 원본은 어느 창도 열지 않고, 스프라이트 클립은 제 창 그대로다 */
SW_TEST_CASE( BuiltinAssetTypesTest, ImagesOpenInTheTexturePanel )
{
    const string textureID = BuiltinAssetTypesTestUtil::findID( "common/textures/rock.dds" );
    SW_EXPECT_EQUAL( textureID, string( EditorAssetTypeRegistry::findPanelTypeForPath( "common/textures/rock.dds" ).getID() ) );
    SW_EXPECT_EQUAL( textureID, string( EditorAssetTypeRegistry::findPanelTypeForPath( "raw/common/textures/rock.png" ).getID() ) );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findPanelTypeForPath( "raw/common/heightfields/hill.png" ).isUnknown() );
    SW_EXPECT_TRUE( EditorAssetTypeRegistry::findPanelTypeForPath( "game/a/hero.sprite.xml" ) == EditorAssetType{ SpriteClipAsset::kAssetType } );
}

/** @brief [BuiltinAssetTypesTest] 새 에셋 틀은 글과 베낄 원본 가운데 하나만 채우고, 만든 파일 이름이 그 틀의 종류로 풀린다 */
SW_TEST_CASE( BuiltinAssetTypesTest, NewAssetTemplatesComeBackToTheirType )
{
    vector<const EditorNewAssetTemplate*> listTemplate;
    EditorAssetTypeRegistry::collectNewAssetTemplates( listTemplate );
    SW_EXPECT_TRUE( listTemplate.size() >= 4 ); // 씬 · 프리팹 · 머티리얼 · 머티리얼 그래프
    for ( const EditorNewAssetTemplate* pTemplate : listTemplate )
    {
        SW_REQUIRE_NOT_NULL( pTemplate );
        SW_EXPECT_TRUE( ( pTemplate->_pText != nullptr ) != ( pTemplate->_pfnSourcePath != nullptr ) );
        SW_EXPECT_TRUE( pTemplate->_pText == nullptr || StringUtil::contains( pTemplate->_pText, "formatVersion=\"%#\"" ) ); // 판을 글에 못 박지 않는다
        StringBuilder<constant::buffer::kMax256> path;
        path.appendFormat( "game/hub/new/%#%#", pTemplate->_pStem, pTemplate->_suffix );
        const EditorAssetTypeRegistration* pType = EditorAssetTypeRegistry::findTypeInfoForPath( path.view() );
        SW_REQUIRE_NOT_NULL( pType );
        SW_EXPECT_TRUE( pType->_pNewAssetTemplate == pTemplate );
    }
}

SW_TEST_FILE_END()
