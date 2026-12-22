#include "pch.h"

#include "Editor/Common/Commands/Play/EditorScreenshotCommands.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"
#include "Engine/Rendering/Renderer/Capture/RenderTargetImageFile.h"
#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    namespace
    {
        struct EditorScreenshotCommandsInternal
        {
            /** @brief 결과를 기다리는 요청 하나입니다. */
            struct PendingCapture
            {
                uint32 _ticket{ 0 }; ///< `ScreenshotRequestQueueSubsystem::requestScreenshot` 의 표
                string _path{};      ///< 그 요청의 파일 경로(알림이 보인다)
            };

            /** @brief 스크린샷 명령이 프레임 사이에 들고 있는 상태입니다. 에디터 범위의 상태 저장소가 소유한다. */
            struct CaptureState
            {
                EditorViewKind         _focusedView{ EditorViewKind::Game }; ///< 마지막으로 포커스를 받은 뷰
                vector<PendingCapture> _listPending{};                       ///< 결과를 기다리는 요청(요청 순서). 결과 전에 단축키를 다시 눌러도 앞 요청의 알림을 잃지 않는다
            };

            static CaptureState& getState() { return getEditorState<CaptureState>(); }

            static void request( string_view path, RHITextureHandle sourceTexture )
            {
                const optional<AbsolutePath> absolutePath = AbsolutePath::tryMake( path );
                if ( absolutePath.has_value() == false )
                    return; // 이름을 잡지 못했다(빈 값) — 이유는 `reserveUniquePath` 가 남겼다
                // 제 표의 결과만 읽는다 — 같은 실행의 다른 요청(시작 인자 사진 · 미리보기 창)과 섞이지 않는다.
                PendingCapture pending;
                pending._path   = absolutePath->str();
                pending._ticket = ScreenshotRequestQueueSubsystem::requestScreenshot( *absolutePath, sourceTexture, RHIFormat::R8G8B8A8_UNORM );
                if ( pending._ticket != 0 )
                    getState()._listPending.push_back( std::move( pending ) );
            }

            /** @brief 끝난 요청 하나를 알립니다. */
            static void notify( ScreenshotTicketState state, const string& path )
            {
                if ( state != ScreenshotTicketState::Written )
                {
                    editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyScreenshotTitle" ), SW_LOCKEY( "EdCommon", "NotifyScreenshotFailed" ), NotificationKind::Error } );
                    return;
                }
                EditorNotificationDesc desc{ SW_LOCKEY( "EdCommon", "NotifyScreenshotSaved" ), path, NotificationKind::Success };
                desc._revealPath = path;
                editor::getSubsystem<EditorNotificationSubsystem>().push( desc );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorScreenshotCommands::captureGameView()
    {
        EditorScreenshotCommandsInternal::request( RenderTargetImageFile::reserveScreenshotPath().str(), nullptr );
    }

    void EditorScreenshotCommands::captureSceneView()
    {
        // 씬 뷰 RT 는 에디터가 요청한 R8G8B8A8_UNORM 이다(`EditorRenderViewSubsystem::ensureViewTargetSize`). 단축키 · 버튼(UI)이 부르므로 UI 쪽 타깃 값을 읽는다.
        const RHITextureHandle renderTarget = editor::getSubsystem<EditorRenderViewSubsystem>().getUITargetState( EditorViewKind::Scene )._renderTarget;
        if ( renderTarget == nullptr )
        {
            editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyScreenshotTitle" ), SW_LOCKEY( "EdCommon", "NotifyScreenshotNoSceneView" ), NotificationKind::Warning } );
            return;
        }
        EditorScreenshotCommandsInternal::request( RenderTargetImageFile::reserveScreenshotPath().str(), renderTarget );
    }

    void EditorScreenshotCommands::captureFocusedView()
    {
        if ( EditorScreenshotCommandsInternal::getState()._focusedView == EditorViewKind::Scene )
            captureSceneView();
        else
            captureGameView();
    }

    void EditorScreenshotCommands::recordFocusedView( EditorViewKind kind )
    {
        EditorScreenshotCommandsInternal::getState()._focusedView = kind;
    }

    void EditorScreenshotCommands::update()
    {
        using Internal = EditorScreenshotCommandsInternal;
        VectorUtil::removeIf( Internal::getState()._listPending, []( const Internal::PendingCapture& pending )
        {
            const ScreenshotTicketState state = ScreenshotRequestQueueSubsystem::findScreenshotResult( pending._ticket );
            if ( state == ScreenshotTicketState::Pending )
                return false;
            Internal::notify( state, pending._path );
            return true;
        } );
    }
} // namespace sw::editor
