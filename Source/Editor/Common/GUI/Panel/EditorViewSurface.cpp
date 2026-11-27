#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorViewSurface.h"

#include "Editor/Common/Backend/EditorUICaptureSubsystem.h"
#include "Editor/Common/Backend/ImGuiRenderer.h"
#include "Editor/Common/Commands/Play/EditorScreenshotCommands.h"
#include "Editor/Common/Workspace/EditorContext.h"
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
                EditorContext* const pContext = editor::findSubsystem<EditorContext>();
                return pContext != nullptr ? &pContext->getSubsystem<EditorRenderViewSubsystem>() : nullptr;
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
        if ( EditorViewTargetUtil::needsResize( view._requestedWidth, view._requestedHeight, width, height ) )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::makeFitViewTarget( kind, width, height ) );
    }

    void EditorViewSurface::markDrawn( EditorViewKind kind, const float2& imageClientPos )
    {
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( pViews != nullptr )
            pViews->markViewDrawn( kind, imageClientPos );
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
        return pViews->isViewRequested( kind ) && pViews->getViewTarget( kind )._renderTarget != 0;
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

    void* EditorViewSurface::registerImage( RHITextureHandle texture )
    {
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( texture == 0 || pViews == nullptr || pViews->getRenderer() == nullptr )
            return nullptr; // 렌더 스레드가 아직 만들지 않았다(다음 프레임)
        return pViews->getRenderer()->registerTexture( texture );
    }

    void EditorViewSurface::unregisterImage( void* pTextureID )
    {
        EditorRenderViewSubsystem* const pViews = EditorViewSurfaceInternal::findRenderViews();
        if ( pTextureID != nullptr && pViews != nullptr && pViews->getRenderer() != nullptr )
            pViews->getRenderer()->unregisterTexture( pTextureID );
    }

    void* EditorViewSurface::registerOverlayTexture( RHITextureHandle texture )
    {
        void* const          pTextureID = registerImage( texture );
        EditorContext* const pContext   = editor::findSubsystem<EditorContext>();
        if ( pTextureID != nullptr && pContext != nullptr )
            pContext->getSubsystem<EditorUICaptureSubsystem>().setTextureExcluded( pTextureID, true );
        return pTextureID;
    }

    void EditorViewSurface::unregisterOverlayTexture( void* pTextureID )
    {
        EditorContext* const pContext = editor::findSubsystem<EditorContext>();
        if ( pTextureID != nullptr && pContext != nullptr )
            pContext->getSubsystem<EditorUICaptureSubsystem>().setTextureExcluded( pTextureID, false ); // ID 칸은 다른 등록이 다시 받는다
        unregisterImage( pTextureID );
    }
} // namespace sw::editor
