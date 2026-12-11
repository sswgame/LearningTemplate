#include "pch.h"

#include "Editor/Common/Commands/Scene/EditorSceneFileCommands.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Backend/Model/FileDialog.h"
#include "Editor/Common/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Common/Commands/Scene/EditorAutosaveCommands.h"
#include "Editor/Common/Config/EditorPaths.h"
#include "Editor/Common/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Common/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorSceneGenerationReset.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/MainWindowSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorSceneFileCommandsInternal
        {
            /// @brief 파일 대화상자의 결과를 받습니다(UI 프레임, `FileDialog::pollResults`). 씬을 쓰지 않고 요청만 남기고 게임 단계 `sceneSession` 이 `saveSceneAsRequested` 로 쓴다.
            static void onSaveSceneDialogResult( const vector<string>& listPath )
            {
                if ( listPath.empty() == false )
                    editor::getSubsystem<EditorWorkspaceSubsystem>().requestSaveSceneAs( listPath[0] ); // 필수: 대화상자 결과는 에디터가 서 있을 때만 온다(종료 때는 `cancelResults` 가 비운다)
            }

            /// @brief 게임 단계 — Save As 대화상자가 고른 디스크 경로에 활성 씬을 쓰고 알립니다. 미저장 확인에서 온 저장이면 이어서 그 동작을 한다.
            static void saveSceneAsRequested( string_view path )
            {
                if ( isPlayStoppedForSceneFile() == false ) // 대화상자를 띄운 뒤 Play 를 눌렀다
                    return;
                EditorNotificationSubsystem& notifications = editor::getSubsystem<EditorNotificationSubsystem>();
                const optional<AbsolutePath> absPath       = AbsolutePath::tryMake( path ); // 대화상자는 절대 경로를 돌려준다
                if ( absPath.has_value() == false || EditorSceneFileCommands::saveActiveSceneAs( *absPath ) == false )
                {
                    notifications.push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySaveFailed" ), NotificationKind::Error } );
                    return;
                }

                notifications.push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySaved" ), NotificationKind::Success } );
                if ( editor::getSubsystem<EditorWorkspaceSubsystem>().getPendingSceneAction() != EditorPendingSceneAction::None )
                    EditorSceneFileCommands::applyUnsavedSceneChoice( EditorUnsavedChoice::Discard );
            }

            /** @brief 플레이 중이면 알리고 false 입니다 — 활성 씬은 플레이 중인 사본이라 바꿔 끼우거나 파일에 쓰지 않는다(유니티도 플레이 중 씬 저장을 막는다). */
            static bool isPlayStoppedForSceneFile()
            {
                if ( EditorPlaySessionSubsystem::isStopped() )
                    return true;
                editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifyStopPlayFirst" ),
                                                                            NotificationKind::Warning } );
                return false;
            }

            static void runPendingSceneAction()
            {
                EditorWorkspaceSubsystem&      ws     = editor::getSubsystem<EditorWorkspaceSubsystem>(); // 필수
                const EditorPendingSceneAction action = ws.getPendingSceneAction();
                const string                   path   = ws.getPendingSceneActionPath();
                ws.clearPendingSceneAction();
                // 실패는 각 함수가 알린다. 씬을 읽지 못했거나 플레이 중일 때가 해당한다.
                if ( action == EditorPendingSceneAction::Load )
                {
                    (void)EditorSceneFileCommands::loadSceneWithoutPrompt( path ); // 실패는 loadSceneWithoutPrompt 가 알린다
                }
                else if ( action == EditorPendingSceneAction::New )
                {
                    (void)EditorSceneFileCommands::tryCreateNewScene(); // 실패는 tryCreateNewScene 이 알린다(플레이 중)
                }
                else if ( action == EditorPendingSceneAction::Quit )
                {
                    // 선택(②): 창 호스트는 헤드리스 실행에 없다. 닫을 창이 없으면 종료 요청도 할 일이 없다.
                    GenericWindow* pWindow = MainWindowSubsystem::findMainWindow();
                    if ( pWindow != nullptr )
                        pWindow->forceClose();
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    bool EditorSceneFileCommands::loadSceneWithoutPrompt( string_view path )
    {
        // 씬을 여는 모든 입구(메뉴 · 콘솔 `scene.open` · 복원 · 미저장 확인 뒤)가 여기로 온다 — 플레이 중에 열면 Stop 이 연 씬을 스냅샷으로 덮는다.
        if ( EditorSceneFileCommandsInternal::isPlayStoppedForSceneFile() == false )
            return false;
        // 에셋 id 로만 연다 - 디스크 경로는 받는 쪽(대화상자 · 개발 명령)이 `AssetPaths::toAssetID` 로 바꿔 온다.
        const string loadPath = AssetPaths::normalizeAssetID( path );
        if ( loadPath.empty() )
        {
            SW_LOG_ERROR_ID( "EditorSceneFileCommands.OpenSceneNotScene", "Open Scene: '%#' is not a scene asset id", path );
            return false;
        }

        SceneSubsystem& sceneManager = editor::getSubsystem<SceneSubsystem>(); // 필수

        if ( sceneManager.requestLoadAsync( loadPath, SceneLoadKind::Tool ) == false )
        {
            // 여기서 알린다. 호출하는 쪽이 이 반환값을 읽지 않으므로, 조용히 false 만 반환하면 사용자가 씬을 선택했는데 아무 일도
            // 일어나지 않고 로그에도 남지 않는다.
            SW_LOG_ERROR_ID( "EditorSceneFileCommands.OpenSceneLoadRequest", "Open Scene: load request failed - %#", loadPath );
            editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySceneOpenFailed" ),
                                                                        NotificationKind::Error } );
            return false;
        }

        editor::getSubsystem<EditorWorkspaceSubsystem>().clearSelection();

        SW_LOG_INFO_ID( "EditorSceneFileCommands.OpenScene", "Open Scene: %#", loadPath );
        return true;
    }

    bool EditorSceneFileCommands::tryOpenScene( string_view path )
    {
        if ( EditorSceneFileCommandsInternal::isPlayStoppedForSceneFile() == false )
            return false;

        EditorWorkspaceSubsystem& workspace = editor::getSubsystem<EditorWorkspaceSubsystem>(); // 필수
        if ( EditorSessionPolicy::needsUnsavedPrompt( workspace.isSceneUnsaved() ) )
        {
            workspace.setPendingSceneAction( EditorPendingSceneAction::Load, path );
            return true;
        }
        return loadSceneWithoutPrompt( path );
    }

    bool EditorSceneFileCommands::tryCreateNewScene()
    {
        if ( EditorSceneFileCommandsInternal::isPlayStoppedForSceneFile() == false )
            return false;

        EditorWorkspaceSubsystem& workspace = editor::getSubsystem<EditorWorkspaceSubsystem>(); // 필수
        if ( EditorSessionPolicy::needsUnsavedPrompt( workspace.isSceneUnsaved() ) )
        {
            workspace.setPendingSceneAction( EditorPendingSceneAction::New );
            return true;
        }

        Scene* pScene = editor::getSubsystem<SceneSubsystem>().createEmptyActiveScene( "Untitled" );
        if ( pScene == nullptr )
        {
            SW_LOG_ERROR_ID( "EditorSceneFileCommands.NewSceneSceneManagerCould", "New Scene: SceneSubsystem could not create an empty scene" );
            return false;
        }
        syncAfterSceneGenerationChange();
        editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifyNewScene" ), NotificationKind::Info } );
        return true;
    }

    void EditorSceneFileCommands::saveFocusedOrScene()
    {
        if ( editor::getSubsystem<IEditorPanelSubsystem>().saveDirtyDocuments( EditorDocumentSaveScope::Focused ) == EditorDocumentSaveResult::AllSaved )
            return; // 포커스 문서를 저장하지 못했거나 없으면 씬을 저장한다
        saveActiveSceneOrPrompt();
    }

    void EditorSceneFileCommands::applyUnsavedSceneChoice( EditorUnsavedChoice choice )
    {
        EditorWorkspaceSubsystem& ws = editor::getSubsystem<EditorWorkspaceSubsystem>(); // 필수
        if ( ws.getPendingSceneAction() == EditorPendingSceneAction::None )
            return;

        EditorNotificationSubsystem& notifications = editor::getSubsystem<EditorNotificationSubsystem>();
        if ( EditorSessionPolicy::shouldSaveBeforeAction( choice ) )
        {
            if ( editor::getSubsystem<IEditorPanelSubsystem>().saveDirtyDocuments( EditorDocumentSaveScope::All ) == EditorDocumentSaveResult::SomeFailed )
            {
                notifications.push( { SW_LOCKEY( "EdCommon", "NotifyEditorTitle" ), SW_LOCKEY( "EdCommon", "NotifyDocumentSaveFailed" ), NotificationKind::Error } );
                return;
            }
            if ( ws.isSceneUnsaved() )
            {
                Scene* pScene = editor::getActiveScene();
                if ( pScene != nullptr && pScene->getSourcePath().empty() == false )
                {
                    if ( saveActiveScene() == false )
                    {
                        notifications.push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySaveFailed" ), NotificationKind::Error } );
                        return;
                    }
                }
                else
                {
                    saveActiveSceneOrPrompt();
                    return;
                }
            }
        }

        if ( EditorSessionPolicy::shouldClearDirtyWithoutSave( choice ) )
        {
            ws.markSceneSaved();
            editor::getSubsystem<IEditorPanelSubsystem>().discardAllDirtyDocuments();
        }

        if ( EditorSessionPolicy::shouldProceedWithAction( choice ) )
            EditorSceneFileCommandsInternal::runPendingSceneAction();
        else
            ws.clearPendingSceneAction();
    }

    void EditorSceneFileCommands::syncAfterSceneGenerationChange()
    {
        // 이전 씬을 가리키던 상태(선택, dirty, Undo, 프리팹 격리)를 버린다. 이유는 `EditorSceneGenerationReset::apply` 에 있다.
        EditorWorkspaceSubsystem& workspace = editor::getSubsystem<EditorWorkspaceSubsystem>();
        const bool                bChanged  = EditorSceneGenerationReset::apply( workspace, editor::getSubsystem<SceneSubsystem>().getSceneGeneration() );
        if ( bChanged && EditorPlaySessionSubsystem::isStopped() )
            workspace.captureSceneDiskBaseline();
    }

    bool EditorSceneFileCommands::tryBeginQuit()
    {
        EditorWorkspaceSubsystem& workspace = editor::getSubsystem<EditorWorkspaceSubsystem>(); // 필수 - 창 닫기 질의는 에디터가 떠 있을 때만 온다
        if ( workspace.getPendingSceneAction() != EditorPendingSceneAction::None )
            return false;

        const bool   bSceneDirty = workspace.isSceneUnsaved();
        const uint32 dirtyDocs   = editor::getSubsystem<IEditorPanelSubsystem>().countDirtyDocuments();
        if ( EditorSessionPolicy::needsQuitPrompt( bSceneDirty, dirtyDocs ) == false )
            return true;

        workspace.setPendingSceneAction( EditorPendingSceneAction::Quit );
        return false;
    }

    void EditorSceneFileCommands::requestExit()
    {
        // 선택(②): 창 호스트는 헤드리스 실행에 없다. 닫을 창이 없으면 할 일이 없다.
        GenericWindow* pWindow = MainWindowSubsystem::findMainWindow();
        if ( pWindow != nullptr )
            (void)pWindow->tryBeginClose(); // 닫기를 거절해도(저장 확인 중) 여기서 할 일이 없다
    }

    bool EditorSceneFileCommands::saveActiveScene()
    {
        if ( EditorSceneFileCommandsInternal::isPlayStoppedForSceneFile() == false )
            return false;
        SceneSubsystem& sceneManager = editor::getSubsystem<SceneSubsystem>();
        const Scene*    pScene       = sceneManager.getActiveScene();
        const string    sourceID     = pScene != nullptr ? pScene->getSourcePath() : string{};
        // 읽기 전용 검사는 쓰기와 같은 해석으로 푼 자리를 본다(R7). 소스가 없거나 못 풀면 SceneSubsystem 가 이유를 남기고 실패한다.
        const optional<DiskPath> targetPath = sourceID.empty() ? nullopt : editor::getSubsystem<AssetPaths>().toDiskPath( sourceID );
        if ( targetPath.has_value() && editor::getSubsystem<EditorWorkspaceSubsystem>().getSceneDocument().getWriter().validateSave( *targetPath ) == false )
            return false;
        return finishSave( sceneManager.saveActiveScene(), sourceID );
    }

    bool EditorSceneFileCommands::saveActiveSceneAs( const AbsolutePath& absPath )
    {
        if ( EditorSceneFileCommandsInternal::isPlayStoppedForSceneFile() == false )
            return false;
        if ( AssetWriter::warnIfReadOnly( absPath, AssetWriteKind::Save ) )
            return false;
        return finishSave( editor::getSubsystem<SceneSubsystem>().saveActiveSceneAs( absPath ), absPath.str() );
    }

    bool EditorSceneFileCommands::finishSave( const bool bSaved, string_view target )
    {
        if ( bSaved == false )
        {
            SW_LOG_ERROR_ID( "EditorSceneFileCommands.SaveSceneSceneManagerCould", "Save Scene: SceneSubsystem could not save '%#'", target );
            return false;
        }
        editor::getSubsystem<EditorWorkspaceSubsystem>().markSceneSaved();
        editor::getSubsystem<EditorWorkspaceSubsystem>().captureSceneDiskBaseline();
        // 정상 저장한 씬의 자동 저장 사본은 지운다 — 남겨 두면 다음 비정상 종료 뒤 이미 저장한 일을 복구하라고 묻는다
        const Scene* pSavedScene = editor::getActiveScene();
        if ( pSavedScene != nullptr )
            EditorAutosaveCommands::onSceneSaved( pSavedScene->getSourcePath() );
        return true;
    }

    void EditorSceneFileCommands::saveActiveSceneOrPrompt()
    {
        if ( EditorSceneFileCommandsInternal::isPlayStoppedForSceneFile() == false )
            return;
        Scene* pScene = editor::getActiveScene();
        if ( pScene != nullptr && pScene->getSourcePath().empty() == false )
        {
            if ( saveActiveScene() )
                editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySaved" ), NotificationKind::Success } );
            else
                editor::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifySceneTitle" ), SW_LOCKEY( "EdCommon", "NotifySaveFailed" ), NotificationKind::Error } );
            return;
        }

        FileDialogParams params{};
        params._type               = FileDialogParams::Kind::Save;
        params._title              = "Save Scene";
        params._description        = "Scene";
        params._bEnableMultiselect = false;
        // 씬 이름은 쿠커의 규칙 하나를 따른다(`EditorAssetTypeRegistry` → `AssetCookPath`). 맨 `.xml` 은 쿠커가 쿠킹하지 않는 이름이다.
        EditorAssetTypeRegistry::appendSuffixes( EditorAssetType{ SceneDocument::kAssetType }, params._listFilterExtension );
        params._initialFolder = EditorPaths::getSceneDialogFolderPath();
        FileDialog::open( params, SW_DELEGATE_FUNCTION( FileDialogDelegate, EditorSceneFileCommandsInternal::onSaveSceneDialogResult ) );
    }
} // namespace sw::editor

namespace sw::editor
{
    // 콘솔 명령 — 시나리오 · 콘솔 입력 줄이 부른다(`DevCommandRegistrySubsystem`). 그 기능 옆에 둔다(언리얼 Exec 명령이 그 시스템 파일에 있는 것과 같다).
    namespace
    {
        struct EditorSceneFileConsoleInternal
        {
            static DevCommandResult runSaveSceneAs( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readAbsolutePath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
                if ( readAbsolutePath.has_value() == false )
                    return DevCommandFailure::make( readAbsolutePath.error()._reason );
                const AbsolutePath& absolutePath = *readAbsolutePath;
                if ( EditorSceneFileCommands::saveActiveSceneAs( absolutePath ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not save the active scene to '%#'", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "saved %#", absolutePath.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runOpenScene( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const expected<AbsolutePath, DevCommandFailure> readAbsolutePath = EditorAssetFileCommands::readSourceFileArgument( listArgument[0] );
                if ( readAbsolutePath.has_value() == false )
                    return DevCommandFailure::make( readAbsolutePath.error()._reason );
                const AbsolutePath& absolutePath = *readAbsolutePath;
                // 씬은 에셋 id 로 연다 - 콘텐츠 트리 · 붙인 디스크 도메인 밖의 파일은 씬의 소스가 될 수 없다.
                const string sceneID = editor::getSubsystem<AssetPaths>().toAssetID( absolutePath );
                if ( sceneID.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' is outside the content root and every mounted disk domain", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                // 미저장 씬이 있어도 대화상자를 띄우는 경로(tryOpenScene)를 쓰지 않고 바로 연다. 무인 실행에서는 대화상자를 아무도 닫지 않는다.
                if ( EditorSceneFileCommands::loadSceneWithoutPrompt( sceneID ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not open '%#'", absolutePath.str() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "opening %#", absolutePath.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( SaveSceneAs, "scene.saveAs", "scene.saveAs <absolute path>", "Save the active scene to a file (an absolute path - scenarios use {out}/...)",
                    &EditorSceneFileConsoleInternal::runSaveSceneAs );
    SW_DEV_COMMAND( OpenScene, "scene.open", "scene.open <path>",
                    "Open a scene file without the unsaved-changes prompt (an asset id, or a path relative to the working folder)",
                    &EditorSceneFileConsoleInternal::runOpenScene );
} // namespace sw::editor

namespace sw::editor
{
    namespace
    {
        struct EditorSceneSessionStepInternal
        {
            /** @brief 게임 단계 — UI(메뉴 · 대화상자 · 콘텐츠 브라우저 · 미저장 확인 창)가 남긴 씬 열기 · 다른 이름 저장 · 확인 선택 요청을 요청한 순서대로 합니다. 씬을 읽고 쓰는 일(`SceneSubsystem`)은 게임 스레드가 한다. */
            static void run( const EditorPlaySessionWriteKey& key )
            {
                vector<EditorSceneFileRequest> listRequest;
                if ( editor::getSubsystem<EditorWorkspaceSubsystem>().takeSceneFileRequests( listRequest ) == false )
                    return;
                for ( const EditorSceneFileRequest& request : listRequest )
                {
                    switch ( request._kind )
                    {
                        case EditorSceneFileRequestKind::Open:
                        {
                            (void)EditorSceneFileCommands::tryOpenScene( request._path ); // 실패는 tryOpenScene 이 알린다
                            break;
                        }
                        case EditorSceneFileRequestKind::SaveAs:
                        {
                            EditorSceneFileCommandsInternal::saveSceneAsRequested( request._path );
                            break;
                        }
                        case EditorSceneFileRequestKind::UnsavedChoice:
                        {
                            // 저장 · 버리기 · 이어지는 동작(열기 · 새 씬 · 종료)은 모두 편집 씬의 일이다 — 플레이 중(창을 띄운 뒤의 Play, 플레이 중 종료)이면 먼저 멈춰 되돌린다.
                            if ( EditorSessionPolicy::shouldProceedWithAction( request._choice ) )
                                EditorPlaySessionSubsystem::stop( key );
                            EditorSceneFileCommands::applyUnsavedSceneChoice( request._choice );
                            break;
                        }
                    }
                }
            }
        };
    } // namespace

    SW_EDITOR_GAME_STEP( SceneSession, "sceneSession", EditorGameStepOrder::kSceneSession, &EditorSceneSessionStepInternal::run );
} // namespace sw::editor
