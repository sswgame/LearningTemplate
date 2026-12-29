#include "pch.h"

#include "Core/File/PathUtil.h"

#include "Editor/AssetTypeActions/EditorAssetThumbnailRenderer.h"
#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 텍스처 — 썸네일은 그 텍스처 자체이고, 읽기 전에는 체크무늬 위 액자다. 뷰포트에 끌어 놓으면 그 텍스처의 스프라이트를 만든다. */
        class TextureAssetTypeActions final : public IEditorAssetTypeActions
        {
        public:
            /** @brief 원본 이미지는 임포트한 DDS 를, 엔진 텍스처는 그 자신을 미리 본다. 원본 id(`raw/<x>/textures/…`)는 같은 상대 경로의 DDS 를 보고, 산출물 자리가 없는 이미지(원본 텍스처 폴더 밖)는 미리보기가 없다. */
            string findImagePreviewPath( string_view path, const EditorAssetIndex& /*index*/ ) const override
            {
                return string_view( PathUtil::getExtension( path ) ) == TextureImporter::kImportedExtension ? string( path ) : TextureImporter::makeImportedTexturePath( path );
            }

            bool drawThumbnail( ImDrawList* pDrawList, const float2& minPosition, const float2& maxPosition ) const override
            {
                return EditorAssetThumbnailRenderer::drawTexture( pDrawList, minPosition, maxPosition );
            }

            [[nodiscard]] bool canPlaceInViewport() const override { return true; }

            void placeInViewport( GameObjectManager* pManager, const utf8* pPath, const EditorPlacementPose& pose ) const override
            {
                (void)EditorAssetCommands::spawnSprite( pManager, pPath, pose ); // 실패는 spawnSprite 가 알린다
            }
        };

        const TextureAssetTypeActions s_textureActions{};

        // 저작 원본 이미지 — 엔진은 원본을 읽지 않으므로 엔진 정의에 없다. 임포트하는 것이 리로드다.
        const EditorAssetTypeRegistration::MatchRule kArrTextureRule[] = {
            EditorAssetTypeRegistration::MatchRule::importSource( TextureImporter::kImportFolder, EditorAssetMatchPriority::Suffix, { "Texture", nullptr, &TextureImporter::importChangedSources } ),
            EditorAssetTypeRegistration::MatchRule::engineType( Texture2D::kAssetType, { "Texture" } ),
        };
    } // namespace

    SW_EDITOR_ASSET_TYPE( Texture, Texture2D::kAssetType.getNameText(), 300, "Texture", "Textures", "Texture Preview", SW_EDITOR_ICON_NAME( "Texture" ), SW_THEME_COLOR_KEY( "Asset", "Texture" ), true, true,
                          kArrTextureRule, nullptr, &s_textureActions );
} // namespace sw::editor
