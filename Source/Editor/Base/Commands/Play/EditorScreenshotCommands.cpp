#include "pch.h"

#include "Editor/Base/Commands/Play/EditorScreenshotCommands.h"

#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Client/Capture/ScreenshotPath.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    namespace
    {
        struct EditorScreenshotCommandsInternal
        {
            static void request( string_view path, RHITextureHandle sourceTexture )
            {
                const optional<AbsolutePath> absolutePath = AbsolutePath::tryMake( path );
                if ( absolutePath.has_value() == false )
                    return; // 이름을 잡지 못했다(빈 값) — 이유는 `reserveUniquePath` 가 남겼다
                // 제 표의 결과만 읽는다 — 같은 실행의 다른 요청(시작 인자 사진 · 미리보기 창)과 섞이지 않는다.
                const uint32 ticket = ScreenshotRequestQueueSubsystem::requestScreenshot( *absolutePath, sourceTexture, RHIFormat::R8G8B8A8_UNORM );
                if ( ticket != 0 )
                    editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().addPendingScreenshot( ticket, absolutePath->str() );
            }

            /** @brief 끝난 요청 하나를 알립니다. */
            static void notify( ScreenshotTicketState state, const string& path )
            {
                if ( state != ScreenshotTicketState::Written )
                {
                    editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyScreenshotTitle" ), SW_LOCKEY( "EdCommon", "NotifyScreenshotFailed" ), NotificationType::Error } );
                    return;
                }
                EditorNotificationDesc desc{ SW_LOCKEY( "EdCommon", "NotifyScreenshotSaved" ), path, NotificationType::Success };
                desc._revealPath = path;
                editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( desc );
            }
        };
    } // namespace

    void EditorScreenshotCommands::captureGameView()
    {
        EditorScreenshotCommandsInternal::request( ScreenshotPath::reserve().str(), nullptr );
    }

    void EditorScreenshotCommands::captureSceneView()
    {
        // 씬 뷰 RT 는 에디터가 요청한 R8G8B8A8_UNORM 이다(`EditorRenderViewSubsystem::ensureViewTargetSize`). 단축키 · 버튼(UI)이 부르므로 UI 쪽 타깃 값을 읽는다.
        const RHITextureHandle renderTarget = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getUITargetState( EditorViewType::Scene )._renderTarget;
        if ( renderTarget == nullptr )
        {
            editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyScreenshotTitle" ), SW_LOCKEY( "EdCommon", "NotifyScreenshotNoSceneView" ), NotificationType::Warning } );
            return;
        }
        EditorScreenshotCommandsInternal::request( ScreenshotPath::reserve().str(), renderTarget );
    }

    void EditorScreenshotCommands::captureFocusedView()
    {
        if ( editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getFocusedView() == EditorViewType::Scene )
            captureSceneView();
        else
            captureGameView();
    }

    void EditorScreenshotCommands::update()
    {
        editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().removePendingScreenshots( []( uint32 ticket, const string& path )
        {
            const ScreenshotTicketState state = ScreenshotRequestQueueSubsystem::findScreenshotResult( ticket );
            if ( state == ScreenshotTicketState::Pending )
                return false;
            EditorScreenshotCommandsInternal::notify( state, path );
            return true;
        } );
    }
} // namespace sw::editor
