#include "pch.h"

#include "Editor/Common/Asset/ModelImport/ModelImporter.h"
#include "Editor/Common/Asset/OutfitAtlasDef.h"
#include "Editor/Common/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Config/EditorThemeColorKey.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/Graphics/Mesh/MeshAssetFormat.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 메시(`.mesh`) — 뷰포트에 끌어 놓으면 그 메시를 그리는 오브젝트를 마우스 아래 바닥에 만든다(언리얼 StaticMeshActor · 유니티 MeshRenderer 끌어 놓기).
         * @details 썸네일과 더블클릭(열기)은 기본 동작 그대로다. 끌어 놓기만 맡는다.
         */
        class MeshAssetTypeActions final : public IEditorAssetTypeActions
        {
        public:
            [[nodiscard]] virtual bool canPlaceInViewport() const override { return true; }

            virtual void placeInViewport( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose ) const override
            {
                (void)EditorAssetCommands::spawnMesh( pManager, pPath, pose ); // 실패는 spawnMesh 가 알린다(편집 금지 · 콘텐츠 트리 밖 경로)
            }
        };

        const MeshAssetTypeActions s_meshActions{};

        /**
         * @brief 아틀라스 정의 규칙입니다. 정의도 메시를 내는 원본이다(유니티 ScriptedImporter 의 주 에셋이 메시인 자리).
         * @details `Path` 라 `.xml` 데이터(`Catchall`)보다 먼저 가져가므로 원본 폴더 아래의 정의만 받는다. 폴더 밖 `*.outfitatlas.xml` 은 데이터로 남는다.
         */
        EditorAssetMatchRule makeOutfitAtlasRule()
        {
            EditorAssetMatchRule rule = EditorAssetMatchRule::importSource( OutfitAtlasDef::kRawFolder, EditorAssetMatchPriority::Path, { "Mesh", nullptr, &OutfitAtlasDef::importChangedSources } );
            rule._pfnAcceptPath       = &OutfitAtlasDef::isRawDefPath;
            return rule;
        }

        // 모델 원본은 임포트하는 것이 리로드다.
        const EditorAssetMatchRule kArrMeshRule[] = {
            EditorAssetMatchRule::engineType( MeshAssetFormat::kAssetType, { "Mesh" } ),
            EditorAssetMatchRule::importSource( ModelImporter::kRawFolder, EditorAssetMatchPriority::Suffix, { "Mesh", nullptr, &ModelImporter::importChangedSources } ),
            makeOutfitAtlasRule(),
        };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Mesh, MeshAssetFormat::kAssetType._name.data(), 1200, "Mesh", "Meshes", nullptr, SW_EDITOR_ICON_NAME( "Cube" ), SW_THEME_COLOR_KEY( "Asset", "Mesh" ), true, true, kArrMeshRule,
                          SW_COUNT_OF( kArrMeshRule ), nullptr, &s_meshActions );
} // namespace sw::editor
