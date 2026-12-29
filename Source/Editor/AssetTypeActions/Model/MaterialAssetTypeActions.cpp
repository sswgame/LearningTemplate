#include "pch.h"

#include "Editor/AssetTypeActions/EditorAssetThumbnailRenderer.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw::editor
{
    namespace
    {
        struct MaterialAssetTypeActionsInternal
        {
            /** @brief 새 머티리얼이 베끼는 엔진 기본 머티리얼 칸입니다. */
            static const DataPath& selectDefaultMaterial( const EngineDefaultAssets& assets ) { return assets._defaultMaterial; }
        };

        /** @brief 머티리얼 — 썸네일은 그 머티리얼이 적은 색 텍스처(알베도)를 공 모양으로 그린 것이고, 텍스처가 없거나 아직 읽기 전이면 스페큘러 음영을 넣은 구 그림이다. 열기는 머티리얼 패널이 맡는다(종류 등록의 패널 제목). */
        const EditorThumbnailActions s_materialActions{ &EditorAssetThumbnailRenderer::drawMaterial, EditorThumbnailImage::MaterialBall };

        /** @brief 새 머티리얼의 틀입니다. 엔진 머티리얼을 베낀다(손으로 만든 머티리얼 XML 은 퍼뮤테이션을 빠뜨리기 쉽다). */
        constexpr EditorNewAssetTemplate kMaterialTemplate{ "material", "Material", "new_material", Material::kExtension, &MaterialAssetTypeActionsInternal::selectDefaultMaterial, nullptr, "name=\"DefaultMaterial\"" };

        // 머티리얼은 `_base=` 의 부모를 로드할 때 펼쳐 넣는다(`DataInheritance`) — 부모를 고치면 로드된 자식도 다시 읽는다(언리얼 부모 머티리얼 → 인스턴스).
        const EditorAssetTypeRegistration::MatchRule kArrMaterialRule[] = { EditorAssetTypeRegistration::MatchRule::engineType( Material::kAssetType, { "Material", nullptr, nullptr, AssetReferenceUse::InlinedAtLoad } ) };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Material, Material::kAssetType.getNameText(), 500, "Material", "Materials", "Material", SW_EDITOR_ICON_NAME( "Material" ), SW_THEME_COLOR_KEY( "Asset", "Material" ), true, true,
                          kArrMaterialRule, &kMaterialTemplate, &s_materialActions );
} // namespace sw::editor
