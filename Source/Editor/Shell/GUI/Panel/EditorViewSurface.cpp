#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorViewSurface.h"

#include "Core/Log/Logger.h"

#include "Editor/Base/Commands/Play/EditorScreenshotCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Shell/Backend/EditorUICaptureSubsystem.h"
#include "Editor/Shell/Backend/ImGuiRenderer.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"

namespace sw::editor
{
    void* EditorViewSurface::getTextureID( EditorViewType type )
    {
        const EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        return pViews != nullptr ? pViews->getUITargetState( type )._pTextureID : nullptr;
    }

    void EditorViewSurface::fitTargetSize( EditorViewType type, uint32 width, uint32 height )
    {
        EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews == nullptr )
            return;
        // UI 는 타깃을 바로 바꾸지 않고 명령으로 보낸다 — 이 UI 프레임 뒤 게임 틱 시작에 적용되고 다음 UI 프레임부터 새 크기를 요청한 것으로 본다(`EditorUICommandQueueSubsystem`).
        const EditorRenderViewSubsystem::ViewTargetState& view = pViews->getUITargetState( type );
        if ( EditorViewRect::needsResize( view._requestedWidth, view._requestedHeight, width, height ) )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitViewTarget( type, width, height ) );
    }

    void* EditorViewSurface::fitPreviewTarget( uint32 targetID, uint32 width, uint32 height )
    {
        const EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews == nullptr )
            return nullptr;
        const EditorRenderViewSubsystem::PreviewTargetState* const pTarget   = pViews->findUIPreviewTargetState( targetID );
        const bool                                                 bNeedsFit = pTarget == nullptr || EditorViewRect::needsResize( pTarget->_state._requestedWidth, pTarget->_state._requestedHeight, width, height );
        if ( bNeedsFit )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitPreviewTarget( targetID, width, height ) );
        return pTarget != nullptr ? pTarget->_state._pTextureID : nullptr;
    }

    void EditorViewSurface::markDrawn( EditorViewType type, const float2& imageClientPosition )
    {
        EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews != nullptr )
            pViews->markViewDrawn( type, imageClientPosition );
    }

    bool EditorViewSurface::wasViewDrawn( EditorViewType type )
    {
        const EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        return pViews != nullptr && pViews->wasViewDrawn( type );
    }

    bool EditorViewSurface::isViewRequested( EditorViewType type )
    {
        const EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews == nullptr )
            return false;
        return pViews->isViewRequested( type ) && pViews->getViewTarget( type )._renderTarget != nullptr;
    }

    void EditorViewSurface::setGameViewInput( bool bFocused, bool bHovered )
    {
        EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews == nullptr )
            return;
        pViews->setGameViewFocused( bFocused );
        pViews->setGameViewHovered( bHovered );
    }

    bool EditorViewSurface::isGameViewFocused()
    {
        const EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        return pViews != nullptr && pViews->isGameViewFocused();
    }

    void EditorViewSurface::recordFocusedView( EditorViewType type )
    {
        EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews != nullptr )
            pViews->recordFocusedView( type );
    }

    void EditorViewSurface::captureScreenshot( EditorViewType type )
    {
        if ( type == EditorViewType::Game )
            EditorScreenshotCommands::captureGameView();
        else
            EditorScreenshotCommands::captureSceneView();
    }

    EditorViewImageRegistration::EditorViewImageRegistration( EditorViewImageUse use )
        : _pTextureID{ nullptr }
        , _texture{ 0 }
        , _use{ use }
    {
    }

    void EditorViewImageRegistration::sync( RHITextureHandle texture )
    {
        const bool bUpToDate = texture == _texture && ( _pTextureID != nullptr || texture == nullptr );
        if ( bUpToDate )
            return;
        release();
        EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( texture == nullptr || pViews == nullptr )
            return;
        const RenderTargetColorSpace colorSpace = _use == EditorViewImageUse::DebugTarget ? RenderTargetColorSpace::Undeclared : RenderTargetColorSpace::DisplaySignal;
        _pTextureID                             = pViews->registerUITexture( texture, colorSpace );
        if ( _pTextureID == nullptr )
            return; // 렌더러가 아직 없다(다음 프레임)
        _texture = texture;
        if ( _use == EditorViewImageUse::Overlay )
            editor::EditorSubsystem::getSubsystem<EditorUICaptureSubsystem>().setTextureExcluded( _pTextureID, true );
    }

    void EditorViewImageRegistration::release()
    {
        if ( _pTextureID == nullptr )
            return;
        EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews != nullptr )
        {
            if ( _use == EditorViewImageUse::Overlay )
                editor::EditorSubsystem::getSubsystem<EditorUICaptureSubsystem>().setTextureExcluded( _pTextureID, false ); // ID 칸은 다른 등록이 다시 받는다
            pViews->unregisterUITexture( _pTextureID );
        }
        _pTextureID = nullptr;
        _texture    = RHITextureHandle{ 0 };
    }

    EditorViewCPUImage::EditorViewCPUImage( const utf8* pPathStem )
        : _pPathStem{ pPathStem }
        , _path{}
        , _handle{}
        , _pTextureID{ nullptr }
    {
    }

    void EditorViewCPUImage::setImage( uint32 width, uint32 height, vector<uint8> rgbaBytes )
    {
        release();
        const EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews == nullptr || pViews->getRHIDevice() == nullptr )
            return;
        TextureCache& textures = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        _path                  = textures.makeUniqueCPUTexturePath( _pPathStem );
        if ( textures.createCPUTexture( _path, width, height, std::move( rgbaBytes ) ) == false )
        {
            SW_LOG_WARNING_ID( "EditorViewSurface.CPUImageNotMade", "%#x%# 미리보기 이미지를 만들지 못했습니다('%#')", width, height, _path );
            _path.clear();
            return;
        }
        _handle = textures.request( _path, TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
        sync();
    }

    void EditorViewCPUImage::sync()
    {
        if ( _pTextureID != nullptr || _handle.isReady() == false )
            return;
        EditorRenderViewSubsystem* const pViews        = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        const Texture2D* const           pTexture      = editor::EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<TextureCache>().find( _path );
        const bool                       bTextureReady = pTexture != nullptr && pTexture->isRHIValid();
        if ( bTextureReady && pViews != nullptr )
            _pTextureID = pViews->registerUITexture( pTexture->getHandle(), pTexture->getRenderTargetColorSpace() );
    }

    void EditorViewCPUImage::release()
    {
        if ( _path.empty() )
            return;
        EditorRenderViewSubsystem* const pViews = editor::EditorSubsystem::findSubsystem<EditorRenderViewSubsystem>();
        if ( pViews != nullptr )
        {
            pViews->unregisterUITexture( _pTextureID );
            pViews->retireAfterDrawn( _handle ); // 이미 낸 draw 스냅샷이 이 텍스처를 그릴 수 있다. 참조(로드 핸들)는 그 프레임들 뒤에 놓는다
        }
        _pTextureID = nullptr;
        _handle     = TextureHandle{};
        if ( AssetManager* const pAssets = editor::EditorSubsystem::findSubsystem<AssetManager>() )
            pAssets->getAssetCache<TextureCache>().releaseCPUTexture( _path );
        _path.clear();
    }
} // namespace sw::editor
