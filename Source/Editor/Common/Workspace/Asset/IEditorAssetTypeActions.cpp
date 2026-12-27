#include "pch.h"

#include "Editor/Common/Workspace/Asset/IEditorAssetTypeActions.h"

#include "Core/Log/Logger.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"

#include "Engine/Rendering/Graphics/Material/MaterialStandardProperty.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

namespace sw::editor
{
    namespace
    {
        struct IEditorAssetTypeActionsInternal
        {
            /** @brief `_base` 로 이은 부모를 따라가는 깊이의 상한입니다. 깨진 데이터의 순환에서도 끝난다. */
            static constexpr uint32 kMaxBaseDepth = 4;

            /** @brief 머티리얼의 참조 칸 @p slotName 이 기본색 텍스처면 true 입니다. 칸 이름의 정본은 표준 칸 표다. */
            static bool isAlbedoSlot( string_view slotName )
            {
                return slotName == MaterialStandardPropertyInfo::getName( MaterialStandardProperty::AlbedoMap ) || slotName == MaterialStandardPropertyInfo::getName( MaterialStandardProperty::BaseColorMap );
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
        if ( _image == EditorThumbnailImage::None || index.isReady() == false )
            return {};
        const string_view            textureKindID = Texture2D::kAssetType.getNameText();
        string                       current{ path };
        vector<EditorAssetReference> listDependency;
        for ( uint32 depth = 0; depth < IEditorAssetTypeActionsInternal::kMaxBaseDepth; ++depth )
        {
            index.findDependencies( current, listDependency );
            string basePath;
            for ( const EditorAssetReference& dependency : listDependency )
            {
                if ( dependency._bInlined )
                {
                    if ( basePath.empty() )
                        basePath = dependency._targetPath; // `_base` 의 부모 — 이 파일이 그림을 적지 않았으면 따라간다
                    continue;
                }
                if ( _image == EditorThumbnailImage::MaterialBall && IEditorAssetTypeActionsInternal::isAlbedoSlot( dependency._slotName ) == false )
                    continue; // 노멀 · 마스크 · 램프는 알베도가 없어도 공에 그리지 않는다
                // 텍스처 종류의 미리보기 규칙(원본이면 그 산출물)을 그대로 쓴다. 다른 종류는 따라가지 않는다(머티리얼이 머티리얼을 적어도 돌지 않는다).
                const EditorAssetTypeRegistration* pInfo    = EditorAssetTypeRegistry::findKindInfoForPath( dependency._targetPath );
                const bool                         bTexture = pInfo != nullptr && pInfo->_pActions != nullptr && string_view{ pInfo->_pID } == textureKindID;
                if ( bTexture == false )
                    continue;
                string preview = pInfo->_pActions->findImagePreviewPath( dependency._targetPath, index );
                if ( preview.empty() == false )
                    return preview;
            }
            if ( basePath.empty() )
                return {};
            current = std::move( basePath );
        }
        return {};
    }
} // namespace sw::editor
