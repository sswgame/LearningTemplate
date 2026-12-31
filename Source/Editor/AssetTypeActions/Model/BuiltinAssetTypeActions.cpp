// 동작(썸네일 · 열기 · 드롭)이 없는 코어 애셋 종류의 등록 줄입니다. 동작이 있는 종류는 그 동작 파일(`<종류>AssetTypeActions.cpp`)이 등록한다.
// 줄마다 독립된 등록이다 — 순서는 `_order` 가 정하고, 경로가 여러 종류에 맞을 때는 규칙의 우선순위(`EditorAssetMatchPriority`)가 정한다.
// 엔진이 읽는 포맷의 접미사는 적지 않는다 — 그 포맷의 엔진 정의(`X::kAssetType`)를 가리킨다. 엔진이 접미사를 더하거나 바꾸면 에디터 판정도 같이 바뀐다.
// 정의에 없는 접미사만 적는다: 엔진이 읽지 않는 저작 원본(높이장 · 스프라이트 이미지), 카탈로그 확장자, 모듈이 읽는 테이블 접미사다.
// 옛 맨 접미사(`.seq` · `.sprite` · `.dialogue` · `.tilemap`)는 두지 않는다.
#include "pch.h"

#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Asset/StrandGroomImporter.h"
#include "Editor/Base/Asset/Texture/HeightfieldImporter.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Editor/Base/Config/EditorThemeTokens.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/AnimationSet.h"
#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Rig/RigAsset.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Audio/Asset/AudioEventLibrary.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Visual/2D/Sprite/SpriteClipAsset.h"
#include "Engine/Rendering/Visual/2D/Sprite/SpriteLibrary.h"
#include "Engine/Rendering/Visual/StrandGroomAsset.h"
#include "Engine/Text/Localization/LocalizationProject.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/LayerWeightsAsset.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/TileMap/TileMapData.h"
#include "Engine/World/TileMap/TileSetAsset.h"

namespace sw::editor
{
    namespace
    {
        struct BuiltinAssetTypeActionsInternal
        {
            /** @brief 시트로 열 수 있는 텍스처 원본입니다 — HDR(`.hdr`)은 밝기 원본(하늘 · 조명)이라 스프라이트 색이 아니다. */
            static bool isSheetSource( string_view path ) { return PathUtil::hasExtension( path, TextureImporter::kHDRSourceExtension ) == false; }
            /** @brief 에디터 테마 토큰 파일입니다. 바뀌면 그 자리에서 테마를 다시 적용한다. */
            static constexpr string_view kArrThemeTokenSuffix[] = { EditorThemeTokens::kExtension };
            /** @brief 모듈이 로드한 데이터 캐시입니다(GameFramework 의 상호작용 테이블 · 원소 규칙 테이블 · 의도 기록). 에디터는 GameFramework 를 모른다. */
            static constexpr string_view kArrModuleDataSuffix[] = { ".interactions.xml", ".elements.xml", ".swreplay" };
            /** @brief 가닥 그룸 종류의 차례입니다(파쇄와 UI 문서 사이). */
            static constexpr int32 kStrandGroomOrder = 1850;

            /** @brief 스프라이트 시트로 쓰는 이미지 규칙들입니다 — 텍스처가 먼저 가져가고(`Fallback`), 스프라이트 클립 패널이 시트로 열 때만 이 종류로 본다. 텍스처의 원본(HDR 빼고)과 임포트한 텍스처다. */
            static EditorAssetTypeRegistration::MatchRule makeSheetSourceRule()
            {
                EditorAssetTypeRegistration::MatchRule rule = EditorAssetTypeRegistration::MatchRule::importSource( TextureImporter::kImportFolder, EditorAssetMatchPriority::Fallback );
                rule._pfnAcceptPath                         = &isSheetSource;
                return rule;
            }
            static EditorAssetTypeRegistration::MatchRule makeSheetTextureRule()
            {
                EditorAssetTypeRegistration::MatchRule rule = EditorAssetTypeRegistration::MatchRule::engineType( Texture2D::kAssetType );
                rule._priority                              = EditorAssetMatchPriority::Fallback;
                return rule;
            }

            /** @brief 머리카락 곡선 원본(`.abc`) 규칙입니다. 임포트하는 것이 리로드다. */
            static EditorAssetTypeRegistration::MatchRule makeRawGroomRule()
            {
                EditorAssetTypeRegistration::MatchRule rule = EditorAssetTypeRegistration::MatchRule::importSource( StrandGroomImporter::kImportFolder, EditorAssetMatchPriority::Path );
                rule._pfnAcceptPath                         = &StrandGroomImporter::isRawGroomPath;
                return rule;
            }

            /** @brief 높이장 원본 규칙입니다. 같은 `.png` 라도 텍스처 원본이 아니고 임포트하는 것이 리로드다. 원본 id `raw/<x>/heightfields/` 아래에서 임포트 결과 경로가 나오는 원본만 높이장이다(`HeightfieldImporter::isRawHeightfieldPath`). */
            static EditorAssetTypeRegistration::MatchRule makeRawHeightfieldRule()
            {
                EditorAssetTypeRegistration::MatchRule rule = EditorAssetTypeRegistration::MatchRule::importSource( HeightfieldImporter::kImportFolder, EditorAssetMatchPriority::Path );
                rule._pfnAcceptPath                         = &HeightfieldImporter::isRawHeightfieldPath;
                return rule;
            }
        };

        /** @brief 시트 그림을 쓰는 종류(스프라이트 클립 · 스프라이트 라이브러리 · 타일 세트) — 썸네일은 그 에셋이 적은 텍스처다. 아직 없으면 종류 아이콘으로 넘어간다. */
        const EditorThumbnailActions s_sheetActions{ nullptr, EditorThumbnailImage::ColorTexture };

        const EditorAssetTypeRegistration::MatchRule kArrAnimationGraphRule[] = { EditorAssetTypeRegistration::MatchRule::engineType( AnimationGraphAsset::kAssetType, AssetReloadRoute::sharedCache( AnimationGraphAsset::kAssetType ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrDialogueGraphRule[]  = { EditorAssetTypeRegistration::MatchRule::engineType( DialogueGraphAsset::kAssetType, AssetReloadRoute::sharedCache( DialogueGraphAsset::kAssetType ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrSpriteClipRule[]     = {
            EditorAssetTypeRegistration::MatchRule::engineType( SpriteClipAsset::kAssetType, AssetReloadRoute::sharedCache( SpriteClipAsset::kAssetType ) ),
            BuiltinAssetTypeActionsInternal::makeSheetSourceRule(),
            BuiltinAssetTypeActionsInternal::makeSheetTextureRule(),
        };
        const EditorAssetTypeRegistration::MatchRule kArrTileMapRule[]       = { EditorAssetTypeRegistration::MatchRule::engineType( TileMapData::kAssetType, AssetReloadRoute::sharedCache( TileMapData::kAssetType ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrTileSetRule[]       = { EditorAssetTypeRegistration::MatchRule::engineType( TileSetAsset::kAssetType, AssetReloadRoute::sharedCache( TileSetAsset::kAssetType ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrSequenceRule[]      = { EditorAssetTypeRegistration::MatchRule::engineType( SequenceAsset::kAssetType, AssetReloadRoute::sharedCache( SequenceAsset::kAssetType ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrSkeletonRule[]      = { EditorAssetTypeRegistration::MatchRule::engineType( Skeleton::kAssetType, AssetReloadRoute::sharedCache( Skeleton::kAssetType, AssetReferenceUse::InlinedAtLoad ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrAnimationClipRule[] = { EditorAssetTypeRegistration::MatchRule::engineType( AnimationClip::kAssetType, AssetReloadRoute::sharedCache( AnimationClip::kAssetType ) ) };
        // 바탕(`_base`)을 읽을 때 펼치므로 바탕이 바뀌면 자식도 다시 읽는다.
        const EditorAssetTypeRegistration::MatchRule kArrAnimationSetRule[]  = { EditorAssetTypeRegistration::MatchRule::engineType( AnimationSet::kAssetType, AssetReloadRoute::sharedCache( AnimationSet::kAssetType, AssetReferenceUse::InlinedAtLoad ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrRigRule[]           = { EditorAssetTypeRegistration::MatchRule::engineType( RigAsset::kAssetType, AssetReloadRoute::sharedCache( RigAsset::kAssetType, AssetReferenceUse::InlinedAtLoad ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrSpriteLibraryRule[] = { EditorAssetTypeRegistration::MatchRule::engineType( SpriteLibrary::kAssetType, AssetReloadRoute::sharedCache( SpriteLibrary::kAssetType, AssetReferenceUse::InlinedAtLoad ) ) };

        const EditorAssetTypeRegistration::MatchRule kArrStrandGroomRule[] = { BuiltinAssetTypeActionsInternal::makeRawGroomRule(),
                                                                               EditorAssetTypeRegistration::MatchRule::engineType( StrandGroomAsset::kAssetType, AssetReloadRoute::sharedCache( StrandGroomAsset::kAssetType ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrHeightfieldRule[] = { BuiltinAssetTypeActionsInternal::makeRawHeightfieldRule(), EditorAssetTypeRegistration::MatchRule::engineType( HeightfieldAsset::kAssetType ) };
        /** @brief 지형이 읽을 때만 읽는다 — 엔진 캐시가 없어 핫 리로드 대상이 아니다(`TerrainComponent::reloadTerrain`). 지형 브러시가 칠해 저장한다. */
        const EditorAssetTypeRegistration::MatchRule kArrLayerWeightsRule[]  = { EditorAssetTypeRegistration::MatchRule::engineType( LayerWeightsAsset::kAssetType ) };
        const EditorAssetTypeRegistration::MatchRule kArrFractureRule[]      = { EditorAssetTypeRegistration::MatchRule::engineType( FractureAsset::kAssetType, AssetReloadRoute::sharedCache( FractureAsset::kAssetType ) ) };
        const EditorAssetTypeRegistration::MatchRule kArrMeshCollisionRule[] = { EditorAssetTypeRegistration::MatchRule::engineType( MeshCollisionAsset::kAssetType, AssetReloadRoute::sharedCache( MeshCollisionAsset::kAssetType ) ) };
        /** @brief UI 문서다. 그 문서로 연 화면을 다시 만든다(`UISubsystem`). */
        const EditorAssetTypeRegistration::MatchRule kArrUIDocumentRule[] = { EditorAssetTypeRegistration::MatchRule::engineType( UIDocumentAsset::kAssetType, { AssetReloadRoute::kAnyCacheHoldingPath } ) };

        /**
         * @brief 카탈로그 데이터와 전용 종류가 없는 데이터 문서입니다.
         * @details 지역화 문서는 로드한 프로젝트를 다시 읽는다(`LocalizationSubsystem`). UI 스타일 시트는 쓰는 화면을 다시 맞춘다. 믹서 그래프 · 이벤트 라이브러리는
         *          오디오 서비스가 지금 쓰는 파일만 다시 읽는다(엔진 캐시 `AudioData`).
         *          끝의 두 줄은 아무 종류도 아닌 카탈로그 데이터이고 다른 모든 종류가 먼저 가져간다(`Catchall`). XML 은 그 경로를 가진 캐시가 다시 읽고, 항목 · 파일 `_base` 로
         *          부모를 펼쳐 넣으므로 부모가 바뀌면 연쇄한다(`AssetReloadCascade`). 부모만 고쳐도 감시가 알려야 하므로 캐시에 없는 파일도 감시 대상이다.
         *          JSON 은 상속이 없고(`DataInheritance.md`) 다시 읽는 캐시도 없어 감시하지 않는다.
         */
        const EditorAssetTypeRegistration::MatchRule kArrDataRule[] = {
            EditorAssetTypeRegistration::MatchRule::suffixes( EditorAssetMatchMode::EndsWith, BuiltinAssetTypeActionsInternal::kArrThemeTokenSuffix, SW_COUNT_OF( BuiltinAssetTypeActionsInternal::kArrThemeTokenSuffix ),
                                                              EditorAssetMatchPriority::Suffix, { nullptr, &EditorThemeSubsystem::importChangedTokenFile } ),
            EditorAssetTypeRegistration::MatchRule::engineType( SourceStringTable::kAssetType, { "StringTable" } ),
            EditorAssetTypeRegistration::MatchRule::engineType( TranslationTable::kAssetType, { "StringTable" } ),
            EditorAssetTypeRegistration::MatchRule::engineType( LocalizationProject::kAssetType, { "StringTable" } ),
            EditorAssetTypeRegistration::MatchRule::engineType( UIStyleSheetAsset::kAssetType, { AssetReloadRoute::kAnyCacheHoldingPath } ),
            EditorAssetTypeRegistration::MatchRule::suffixes( EditorAssetMatchMode::EndsWith, BuiltinAssetTypeActionsInternal::kArrModuleDataSuffix, SW_COUNT_OF( BuiltinAssetTypeActionsInternal::kArrModuleDataSuffix ),
                                                              EditorAssetMatchPriority::Suffix, { AssetReloadRoute::kAnyCacheHoldingPath, nullptr, nullptr, AssetReferenceUse::InlinedAtLoad } ),
            EditorAssetTypeRegistration::MatchRule::engineType( AudioMixerDef::kAssetType, { AssetReloadRoute::kAnyCacheHoldingPath } ),
            EditorAssetTypeRegistration::MatchRule::engineType( AudioEventLibrary::kAssetType, { AssetReloadRoute::kAnyCacheHoldingPath } ),
            EditorAssetTypeRegistration::MatchRule::suffixes( EditorAssetMatchMode::Extension, EditorContentScan::kArrDataXMLExtension, SW_COUNT_OF( EditorContentScan::kArrDataXMLExtension ),
                                                              EditorAssetMatchPriority::Catchall, { AssetReloadRoute::kAnyCacheHoldingPath, nullptr, nullptr, AssetReferenceUse::InlinedAtLoad } ),
            EditorAssetTypeRegistration::MatchRule::suffixes( EditorAssetMatchMode::Extension, EditorContentScan::kArrDataJSONExtension, SW_COUNT_OF( EditorContentScan::kArrDataJSONExtension ),
                                                              EditorAssetMatchPriority::Catchall ),
        };
    } // namespace

    // 필드는 표시 이름, 브라우저 라벨, 패널 제목, 아이콘 이름, 테마 색 키, Other 제외, 임포트, 규칙, 규칙 수, 새 에셋 틀, 동작 순서다.
    SW_EDITOR_ASSET_TYPE( AnimationGraph, AnimationGraphAsset::kAssetType.getNameText(), 700, "AnimationGraph", "Animation", "Animation Graph", SW_EDITOR_ICON_NAME( "AnimationGraph" ),
                          SW_THEME_COLOR_KEY( "Asset", "AnimationGraph" ), true, true, kArrAnimationGraphRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( DialogueGraph, DialogueGraphAsset::kAssetType.getNameText(), 800, "Dialogue", "Dialogue", "Dialogue Graph", SW_EDITOR_ICON_NAME( "Dialogue" ), SW_THEME_COLOR_KEY( "Asset", "DialogueGraph" ), true, true, kArrDialogueGraphRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( SpriteClip, SpriteClipAsset::kAssetType.getNameText(), 900, "SpriteClip", "Sprite", "Sprite Clip", SW_EDITOR_ICON_NAME( "Sprite" ), SW_THEME_COLOR_KEY( "Asset", "SpriteClip" ), true,
                          true, kArrSpriteClipRule, nullptr, &s_sheetActions );
    SW_EDITOR_ASSET_TYPE( TileMap, TileMapData::kAssetType.getNameText(), 1000, "TileMap", "Tile Map", "Tile Map Tool", SW_EDITOR_ICON_NAME( "TileMap" ), SW_THEME_COLOR_KEY( "Asset", "TileMap" ), true,
                          true, kArrTileMapRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( TileSet, TileSetAsset::kAssetType.getNameText(), 1050, "TileSet", "Tile Sets", "Tile Set Editor", SW_EDITOR_ICON_NAME( "TileMap" ), SW_THEME_COLOR_KEY( "Asset", "TileMap" ), true,
                          true, kArrTileSetRule, nullptr, &s_sheetActions );
    SW_EDITOR_ASSET_TYPE( Sequence, SequenceAsset::kAssetType.getNameText(), 1100, "Sequence", "Seq", "Sequencer", SW_EDITOR_ICON_NAME( "Sequence" ), SW_THEME_COLOR_KEY( "Asset", "Sequence" ), true, true,
                          kArrSequenceRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( Skeleton, Skeleton::kAssetType.getNameText(), 1300, "Skeleton", "Skeletons", nullptr, SW_EDITOR_ICON_NAME( "Skeleton" ), SW_THEME_COLOR_KEY( "Asset", "Skeleton" ), true, true,
                          kArrSkeletonRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( AnimationClip, AnimationClip::kAssetType.getNameText(), 1400, "AnimationClip", "Clips", nullptr, SW_EDITOR_ICON_NAME( "AnimationClip" ), SW_THEME_COLOR_KEY( "Asset", "AnimationClip" ),
                          true, true, kArrAnimationClipRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( AnimationSet, AnimationSet::kAssetType.getNameText(), 1450, "AnimationSet", "Clip Sets", nullptr, SW_EDITOR_ICON_NAME( "AnimationClip" ), SW_THEME_COLOR_KEY( "Asset", "AnimationClip" ),
                          true, true, kArrAnimationSetRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( SpriteLibrary, SpriteLibrary::kAssetType.getNameText(), 950, "SpriteLibrary", "Sprite Libraries", nullptr, SW_EDITOR_ICON_NAME( "Sprite" ), SW_THEME_COLOR_KEY( "Asset", "SpriteClip" ), true,
                          true, kArrSpriteLibraryRule, nullptr, &s_sheetActions );
    SW_EDITOR_ASSET_TYPE( Rig, RigAsset::kAssetType.getNameText(), 1500, "Rig", "Rigs", nullptr, SW_EDITOR_ICON_NAME( "Rig" ), SW_THEME_COLOR_KEY( "Asset", "Rig" ), true, true, kArrRigRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( Heightfield, HeightfieldAsset::kAssetType.getNameText(), 1600, "Heightfield", "Heightfields", nullptr, SW_EDITOR_ICON_NAME( "Heightfield" ), SW_THEME_COLOR_KEY( "Asset", "Heightfield" ), true, true, kArrHeightfieldRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( LayerWeights, LayerWeightsAsset::kAssetType.getNameText(), 1700, "LayerWeights", "Layer Weights", nullptr, SW_EDITOR_ICON_NAME( "Palette" ), SW_THEME_COLOR_KEY( "Asset", "LayerWeights" ), true, false, kArrLayerWeightsRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( Fracture, FractureAsset::kAssetType.getNameText(), 1800, "Fracture", "Fractures", nullptr, SW_EDITOR_ICON_NAME( "Fracture" ), SW_THEME_COLOR_KEY( "Asset", "Fracture" ), true, true,
                          kArrFractureRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( MeshCollision, MeshCollisionAsset::kAssetType.getNameText(), 1810, "MeshCollision", "Mesh Collisions", nullptr, SW_EDITOR_ICON_NAME( "Fracture" ), SW_THEME_COLOR_KEY( "Asset", "Fracture" ), true, true,
                          kArrMeshCollisionRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( StrandGroom, StrandGroomAsset::kAssetType.getNameText(), BuiltinAssetTypeActionsInternal::kStrandGroomOrder, "StrandGroom", "Grooms", nullptr, SW_EDITOR_ICON_NAME( "Rig" ), SW_THEME_COLOR_KEY( "Asset", "Rig" ), true, true,
                          kArrStrandGroomRule, nullptr, nullptr );
    SW_EDITOR_ASSET_TYPE( UIDocument, UIDocumentAsset::kAssetType.getNameText(), 1900, "UIDocument", "UI Documents", "UI Preview", SW_EDITOR_ICON_NAME( "Widget" ), SW_THEME_COLOR_KEY( "Asset", "UIDocument" ),
                          true, false, kArrUIDocumentRule, nullptr, nullptr );
    // Data 는 맨 뒤다 — 플러그인 종류는 그 앞(< 9000)에 둔다.
    SW_EDITOR_ASSET_TYPE( Data, EditorAssetTypeIDs::kData, 9000, "Data", "Data", nullptr, SW_EDITOR_ICON_NAME( "Table" ), SW_THEME_COLOR_KEY( "Asset", "Data" ), false, false, kArrDataRule, nullptr, nullptr );
} // namespace sw::editor
