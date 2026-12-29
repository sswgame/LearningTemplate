#include "pch.h"

#include "Editor/Base/Asset/ModelImport/ModelImporter.h"
#include "Editor/Base/Asset/OutfitAtlasDef.h"
#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Visual/StrandGroomAsset.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 메시(`.mesh`) — 뷰포트에 끌어 놓으면 그 메시를 그리는 오브젝트를 마우스 아래 바닥에 만든다(언리얼 StaticMeshActor · 유니티 MeshRenderer 끌어 놓기).
         * @details 썸네일은 그 메시를 렌더한 그림이다. 더블클릭(열기)은 기본 동작 그대로다.
         */
        class MeshAssetTypeActions final : public IEditorAssetTypeActions
        {
        public:
            /** @brief 이 종류에는 임포트 원본(모델 · 아틀라스 정의)과 그룸도 든다 — 메시 컴포넌트가 읽는 `.mesh` 만 렌더한다. */
            EditorThumbnailSubject findThumbnailSubject( string_view path ) const override
            {
                return MeshAssetFormat::isMeshAssetPath( path ) ? EditorThumbnailSubject::Mesh : EditorThumbnailSubject::None;
            }

            [[nodiscard]] bool canPlaceInViewport() const override { return true; }

            void placeInViewport( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose ) const override
            {
                (void)EditorAssetCommands::spawnMesh( pManager, pPath, pose ); // 실패는 spawnMesh 가 알린다(편집 금지 · 콘텐츠 트리 밖 경로)
            }
        };

        const MeshAssetTypeActions s_meshActions{};

        /**
         * @brief 아틀라스 정의 규칙입니다. 정의도 메시를 내는 원본이다(유니티 ScriptedImporter 의 주 에셋이 메시인 자리).
         * @details `Path` 라 `.xml` 데이터(`Catchall`)보다 먼저 가져가므로 원본 폴더 아래의 정의만 받는다. 폴더 밖 `*.outfitatlas.xml` 은 데이터로 남는다.
         */
        EditorAssetTypeRegistration::MatchRule makeOutfitAtlasRule()
        {
            EditorAssetTypeRegistration::MatchRule rule = EditorAssetTypeRegistration::MatchRule::importSource( OutfitAtlasDef::kImportFolder, EditorAssetMatchPriority::Path, { "Mesh", nullptr, &OutfitAtlasDef::importChangedSources } );
            rule._pfnAcceptPath                         = &OutfitAtlasDef::isRawDefPath;
            return rule;
        }

        /**
         * @brief 가닥 그룸(`.groom`)을 메시 미리보기 창이 문서로 받게 하는 규칙입니다 — 그룸 종류(StrandGroom)가 먼저 가져가고(`Fallback`), 메시 미리보기 창이 포커스한 그룸을 열 때만 이 종류로 본다.
         * @details 스프라이트 클립 창이 텍스처를 시트로 여는 것과 같은 꼴이다(`BuiltinAssetTypeActions.cpp` 의 `makeSheetTextureRule`). 그룸 전용 창을 두지 않는다 — 보는 것이 가닥 수 · 굵기뿐이라
         *          미리보기 씬 · 카메라 · 다시 읽기를 메시 미리보기와 나눠 쓴다. 핫 리로드 길은 그룸 종류의 규칙이 정한다(여기는 비운다).
         */
        EditorAssetTypeRegistration::MatchRule makeGroomPreviewRule()
        {
            EditorAssetTypeRegistration::MatchRule rule = EditorAssetTypeRegistration::MatchRule::engineType( StrandGroomAsset::kAssetType );
            rule._priority                              = EditorAssetMatchPriority::Fallback;
            return rule;
        }

        // 모델 원본은 임포트하는 것이 리로드다.
        const EditorAssetTypeRegistration::MatchRule kArrMeshRule[] = {
            EditorAssetTypeRegistration::MatchRule::engineType( MeshAssetFormat::kAssetType, { "Mesh" } ),
            EditorAssetTypeRegistration::MatchRule::importSource( ModelImporter::kImportFolder, EditorAssetMatchPriority::Suffix, { "Mesh", nullptr, &ModelImporter::importChangedSources } ),
            makeOutfitAtlasRule(),
            makeGroomPreviewRule(),
        };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Mesh, MeshAssetFormat::kAssetType.getNameText(), 1200, "Mesh", "Meshes", nullptr, SW_EDITOR_ICON_NAME( "Cube" ), SW_THEME_COLOR_KEY( "Asset", "Mesh" ), true, true, kArrMeshRule, nullptr, &s_meshActions );
} // namespace sw::editor
