#include "pch.h"

#include "Editor/Common/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Core/File/PathText.h"
#include "Core/Log/Logger.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"

#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

namespace sw::editor
{
    namespace
    {
        struct EditorAssetTypeActionsInternal
        {
            /** @brief `_base` 로 이은 부모를 따라가는 깊이의 상한입니다. 깨진 데이터의 순환에서도 끝난다. */
            static constexpr uint32 kMaxBaseDepth = 4;

            /** @brief 텍스처 이름이 색 그림일 가능성입니다. 클수록 먼저 고르고 `kDataChannel` 은 고르지 않는다. */
            static constexpr uint32 kDataChannel    = 0; ///< 색이 아닌 채널(노멀 · ORM · 거칠기 · 마스크 …)
            static constexpr uint32 kUnknownChannel = 1; ///< 이름으로는 모른다 — 적힌 차례로 고른다
            static constexpr uint32 kColorChannel   = 2; ///< 색 그림(알베도 · 디퓨즈)

            /** @brief 파일 이름을 `_` · `.` · `-` 로 나눈 낱말 가운데 색 그림을 뜻하는 것입니다(소문자 — 색인의 에셋 id 는 소문자다). */
            static constexpr string_view kArrColorWord[] = { "albedo", "albedomap", "basecolor", "color", "colormap", "col", "diffuse", "diff" };
            /** @brief 색이 아닌 채널을 뜻하는 낱말입니다(Poly Haven 의 `nor` · `arm` · `rough` · `disp` 포함). */
            static constexpr string_view kArrDataWord[] = { "normal", "nor", "nrm", "orm", "arm", "roughness", "rough", "metallic", "metal", "occlusion",
                                                            "ao", "mask", "spec", "emissive", "emission", "height", "disp", "noise", "lut" };

            template <size_t kCount>
            static bool containsWord( const string_view ( &arrWord )[kCount], string_view word )
            {
                for ( const string_view listed : arrWord )
                {
                    if ( listed == word )
                        return true;
                }
                return false;
            }

            /** @brief 텍스처 @p assetID 의 파일 이름으로 색 그림일 가능성을 매깁니다. 채널 낱말이 하나라도 있으면 `kDataChannel` 입니다(`color_mask` 는 마스크다). */
            static uint32 scoreColorTextureName( string_view assetID )
            {
                const string_view fileName = PathText::getFileNamePart( assetID );
                uint32            score    = kUnknownChannel;
                size_t            begin    = 0;
                for ( size_t index = 0; index <= fileName.size(); ++index )
                {
                    const bool bWordEnd = index == fileName.size() || fileName[index] == '_' || fileName[index] == '.' || fileName[index] == '-';
                    if ( bWordEnd == false )
                        continue;
                    const string_view word = fileName.substr( begin, index - begin );
                    begin                  = index + 1;
                    if ( containsWord( kArrDataWord, word ) )
                        return kDataChannel;
                    if ( containsWord( kArrColorWord, word ) )
                        score = kColorChannel;
                }
                return score;
            }
        };
    } // namespace

    bool IEditorAssetTypeActions::drawThumbnail( ImDrawList* /*pDrawList*/, const float2& /*minPosition*/, const float2& /*maxPosition*/ ) const
    {
        return false;
    }

    bool IEditorAssetTypeActions::open( string_view /*relativePath*/ ) const
    {
        return false;
    }

    void IEditorAssetTypeActions::placeInViewport( GameObjectManager* /*pManager*/, const utf8* pPath, const EditorPlacementPose& /*pose*/ ) const
    {
        SW_LOG_ERROR_ID( "EditorAssetTypeActions.PlaceNotImplemented", "'%#': the asset type says it can be placed in the viewport but does not implement placeInViewport - nothing was placed",
                         pPath );
    }

    string EditorThumbnailActions::findImagePreviewPath( string_view path, const EditorAssetIndex& index ) const
    {
        return _image == EditorThumbnailImage::None ? string{} : findColorTexturePreview( index, path );
    }

    string EditorThumbnailActions::findColorTexturePreview( const EditorAssetIndex& index, string_view assetID )
    {
        if ( index.isReady() == false )
            return {};
        const string_view            textureKindID = Texture2D::kAssetType.getNameText();
        string                       current{ assetID };
        vector<EditorAssetReference> listDependency;
        for ( uint32 depth = 0; depth < EditorAssetTypeActionsInternal::kMaxBaseDepth; ++depth )
        {
            index.findDependencies( current, listDependency );
            string bestPreview;
            uint32 bestScore = EditorAssetTypeActionsInternal::kDataChannel;
            string basePath;
            for ( const EditorAssetReference& dependency : listDependency )
            {
                if ( dependency._bInlined )
                {
                    if ( basePath.empty() )
                        basePath = dependency._targetPath; // `_base` 의 부모 — 이 파일에 색 그림이 없으면 따라간다
                    continue;
                }
                // 텍스처 종류의 미리보기 규칙(원본이면 그 산출물)을 그대로 쓴다. 다른 종류는 따라가지 않는다(머티리얼이 머티리얼을 적어도 돌지 않는다).
                const EditorAssetTypeRegistration* pInfo    = EditorAssetTypeRegistry::findKindInfoForPath( dependency._targetPath );
                const bool                         bTexture = pInfo != nullptr && pInfo->_pActions != nullptr && string_view{ pInfo->_pID } == textureKindID;
                if ( bTexture == false )
                    continue;
                const uint32 score = EditorAssetTypeActionsInternal::scoreColorTextureName( dependency._targetPath );
                if ( score <= bestScore )
                    continue; // 같은 점수면 먼저 적힌 것이 남는다
                string preview = pInfo->_pActions->findImagePreviewPath( dependency._targetPath, index );
                if ( preview.empty() )
                    continue;
                bestScore   = score;
                bestPreview = std::move( preview );
            }
            if ( bestPreview.empty() == false )
                return bestPreview;
            if ( basePath.empty() )
                return {};
            current = std::move( basePath );
        }
        return {};
    }
} // namespace sw::editor
