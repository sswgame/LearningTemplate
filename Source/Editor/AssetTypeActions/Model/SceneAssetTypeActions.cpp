#include "pch.h"

#include "Editor/AssetTypeActions/EditorAssetThumbnailRenderer.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"

#include "Engine/World/Scene/SceneDocument.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 씬 — 나침반 썸네일. 열기 · 뷰포트 드롭 모두 씬을 연다(저장하지 않은 변경은 확인을 띄운다). */
        class SceneAssetTypeActions final : public IEditorAssetTypeActions
        {
        public:
            bool drawThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition ) const override
            {
                return EditorAssetThumbnailRenderer::drawScene( pDrawList, minPosition, maxPosition );
            }

            // 뷰포트에 놓아도 연다(놓을 수 있는 종류가 아니다 — 뷰포트 고스트가 "놓으면 연다" 고 알린다). 언리얼도 맵을 뷰포트에 끌면 연다.
            // 여는 일은 게임 단계가 한다(`EditorSceneSessionSubsystem::requestLoadScene` → `EditorGameStepOrder::kSceneSession`) — 콘텐츠 브라우저(UI)는 요청만 남긴다. 실패는 그때 씬 명령이 알린다.
            [[nodiscard]] bool open( string_view relativePath ) const override
            {
                editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().requestLoadScene( relativePath );
                return true;
            }
        };

        const SceneAssetTypeActions s_sceneActions{};

        /** @brief 새 씬의 틀입니다. 빈 씬 오브젝트 목록과 스트리밍을 끈 씬 설정입니다. */
        constexpr EditorNewAssetTemplate kSceneTemplate{
            "scene", "Scene", "new_scene", SceneDocument::kAssetType.findCanonicalSourceSuffix(), nullptr,
            "<Scene formatVersion=\"%#\" name=\"NewScene\">\n\t<SceneSettings _bStreaming=\"false\" _unloadMargin=\"0\" _maxCellLoadsPerFrame=\"0\" _addToWorldBudgetMicroseconds=\"0\"><_cellGrid _cellSize=\"0\" _loadingRadius=\"0\"/></SceneSettings><gameObjects>\n\t</gameObjects>\n</Scene>\n",
            nullptr, SceneDocument::kAssetType._formatVersion };

        /**
         * @brief 씬은 쿠커가 쿠킹하는 이름만이다(`AssetCookPath`). 에디터가 접미사를 따로 적으면 쿠커가 쿠킹하지 않는 이름(`_scene.xml`, 아무 `.xml`,
         *        확장자 없는 `.scene`)도 씬으로 열고 저장하게 되어 에디터에서는 되고 배포본에는 없다.
         */
        const EditorAssetTypeRegistration::MatchRule kArrSceneRule[] = { EditorAssetTypeRegistration::MatchRule::cookableSource( SceneDocument::kAssetType ) };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Scene, SceneDocument::kAssetType.getNameText(), 100, "Scene", "Scenes", nullptr, SW_EDITOR_ICON_NAME( "Scene" ), SW_THEME_COLOR_KEY( "Base", "Accent" ), true, false, kArrSceneRule, &kSceneTemplate, &s_sceneActions );
} // namespace sw::editor
