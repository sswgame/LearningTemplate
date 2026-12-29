#include "pch.h"

#include "Editor/AssetTypeActions/EditorAssetThumbnailRenderer.h"
#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/World/Object/Prefab/PrefabAsset.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 프리팹 — 렌더한 썸네일(그릴 메시가 없으면 등각 큐브). 뷰포트에 끌어 놓으면 그 위치에 스폰한다(열기는 프리팹 편집기 패널). */
        class PrefabAssetTypeActions final : public IEditorAssetTypeActions
        {
        public:
            bool drawThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition ) const override
            {
                return EditorAssetThumbnailRenderer::drawPrefab( pDrawList, minPosition, maxPosition );
            }

            EditorThumbnailSubject findThumbnailSubject( string_view /*path*/ ) const override { return EditorThumbnailSubject::Prefab; }

            [[nodiscard]] bool canPlaceInViewport() const override { return true; }

            void placeInViewport( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose ) const override
            {
                EditorAssetCommands::PrefabSpawnDesc desc;
                desc._pPose = &pose;
                (void)EditorAssetCommands::spawnPrefab( pManager, pPath, desc ); // 실패는 spawnPrefab 이 알린다(편집 금지 · 읽지 못한 프리팹)
            }
        };

        const PrefabAssetTypeActions s_prefabActions{};

        /** @brief 새 프리팹의 틀입니다. 구성 요소가 없는 게임 오브젝트 하나입니다. */
        constexpr EditorNewAssetTemplate kPrefabTemplate{
            "prefab", "Prefab", "new_prefab", PrefabAsset::kAssetType.findCanonicalSourceSuffix(), nullptr,
            "<Prefab formatVersion=\"%#\" name=\"NewPrefab\">\n\t<GameObject _schemaVersion=\"0\" _name=\"NewPrefab\" _bActive=\"true\">\n"
            "\t\t<_listComponent>\n\t\t</_listComponent>\n\t</GameObject>\n</Prefab>\n",
            nullptr, PrefabAsset::kAssetType._formatVersion };

        /** @brief 프리팹은 쿠커가 쿠킹하는 저작 소스만이다(`AssetCookPath`). 쿠킹된 산출물(`.prefab.bin`)은 에셋이 아니다(`PrefabAsset::saveToFile` 은 소스만 쓴다). */
        const EditorAssetTypeRegistration::MatchRule kArrPrefabRule[] = { EditorAssetTypeRegistration::MatchRule::cookableSource( PrefabAsset::kAssetType, { "Prefab", nullptr, nullptr, AssetReferenceUse::InlinedAtLoad } ) };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Prefab, PrefabAsset::kAssetType.getNameText(), 200, "Prefab", "Prefabs", "Prefab Window", SW_EDITOR_ICON_NAME( "Prefab" ), SW_THEME_COLOR_KEY( "Asset", "Prefab" ), true, true,
                          kArrPrefabRule, &kPrefabTemplate, &s_prefabActions );
} // namespace sw::editor
