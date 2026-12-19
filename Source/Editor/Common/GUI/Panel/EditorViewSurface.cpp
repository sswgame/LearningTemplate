#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorViewSurface.h"

#include "Editor/Common/Backend/EditorUICaptureSubsystem.h"
#include "Editor/Common/Backend/ImGuiRenderer.h"
#include "Editor/Common/Commands/Play/EditorScreenshotCommands.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/EditorUICommandQueueSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorViewSurfaceInternal
        {
            static EditorRenderViewSubsystem* findRenderViews()
            {
                const bool bEditorActive = editor::isEditorShellActive();
                return bEditorActive ? &editor::getSubsystem<EditorRenderViewSubsystem>() : nullptr;
            }
        };
    } // namespace

    void* EditorViewSurface::getTextureID( EditorViewKind kind )
    {
        const EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        return pViews != nullptr ? pViews->getUITargetState( kind )._pTextureID : nullptr;
    }

    void EditorViewSurface::fitTargetSize( EditorViewKind kind, uint32 width, uint32 height )
    {
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( pViews == nullptr )
            return;
        // UI 는 타깃을 바로 바꾸지 않고 명령으로 보낸다 — 이 UI 프레임 뒤 게임 틱 시작에 적용되고 다음 UI 프레임부터 새 크기를 요청한 것으로 본다(`EditorUICommandQueueSubsystem`).
        const EditorViewTargetState& view = pViews->getUITargetState( kind );
        if ( EditorViewRect::needsResize( view._requestedWidth, view._requestedHeight, width, height ) )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitViewTarget( kind, width, height ) );
    }

    void EditorViewSurface::markDrawn( EditorViewKind kind, const float2& imageClientPosition )
    {
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( pViews != nullptr )
            pViews->markViewDrawn( kind, imageClientPosition );
    }

    bool EditorViewSurface::wasViewDrawn( EditorViewKind kind )
    {
        const EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        return pViews != nullptr && pViews->wasViewDrawn( kind );
    }

    bool EditorViewSurface::isViewRequested( EditorViewKind kind )
    {
        const EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( pViews == nullptr )
            return false;
        return pViews->isViewRequested( kind ) && pViews->getViewTarget( kind )._renderTarget != nullptr;
    }

    void EditorViewSurface::setGameViewInput( bool bFocused, bool bHovered )
    {
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( pViews == nullptr )
            return;
        pViews->setGameViewFocused( bFocused );
        pViews->setGameViewHovered( bHovered );
    }

    bool EditorViewSurface::isGameViewFocused()
    {
        const EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        return pViews != nullptr && pViews->isGameViewFocused();
    }

    void EditorViewSurface::recordFocusedView( EditorViewKind kind )
    {
        EditorScreenshotCommands::recordFocusedView( kind );
    }

    void EditorViewSurface::captureScreenshot( EditorViewKind kind )
    {
        if ( kind == EditorViewKind::Game )
            EditorScreenshotCommands::captureGameView();
        else
            EditorScreenshotCommands::captureSceneView();
    }

    EditorViewImageSlot::EditorViewImageSlot( EditorViewImageUse use )
        : _pTextureID{ nullptr }
        , _texture{ 0 }
        , _use{ use }
    {
    }

    void EditorViewImageSlot::sync( RHITextureHandle texture )
    {
        const bool bUpToDate = texture == _texture && ( _pTextureID != nullptr || texture == nullptr );
        if ( bUpToDate )
            return;
        release();
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( texture == nullptr || pViews == nullptr )
            return;
        const RenderTargetColorSpace colorSpace = _use == EditorViewImageUse::DebugTarget ? RenderTargetColorSpace::Undeclared : RenderTargetColorSpace::DisplaySignal;
        _pTextureID                             = pViews->registerUITexture( texture, colorSpace );
        if ( _pTextureID == nullptr )
            return; // 렌더러가 아직 없다(다음 프레임)
        _texture = texture;
        if ( _use == EditorViewImageUse::Overlay )
            editor::getSubsystem<EditorUICaptureSubsystem>().setTextureExcluded( _pTextureID, true );
    }

    void EditorViewImageSlot::release()
    {
        if ( _pTextureID == nullptr )
            return;
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( pViews != nullptr )
        {
            if ( _use == EditorViewImageUse::Overlay )
                editor::getSubsystem<EditorUICaptureSubsystem>().setTextureExcluded( _pTextureID, false ); // ID 칸은 다른 등록이 다시 받는다
            pViews->unregisterUITexture( _pTextureID );
        }
        _pTextureID = nullptr;
        _texture    = RHITextureHandle{ 0 };
    }
} // namespace sw::editor
