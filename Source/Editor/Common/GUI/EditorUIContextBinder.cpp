#include "pch.h"

#include "Editor/Common/GUI/EditorUIContextBinder.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationScenario.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Common/Commands/Asset/EditorSaveFileLock.h"
#include "Editor/Common/GUI/Panel/EditorDockLayout.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include <imgui.h>
#include <implot.h>

namespace sw::editor
{
    void EditorUIContextBinder::publish( const EditorUIContextBinder& state )
    {
        using BinderRegistry = NamedEntryRegistry<EditorUIBinderRegistration>;
        for ( uint32 index = 0; index < BinderRegistry::getCount(); ++index )
        {
            const EditorUIBinderRegistration& registration = BinderRegistry::getAt( index );
            if ( registration._pfnBind != nullptr )
                registration._pfnBind( state );
        }
    }

    EditorUIContextBinder EditorUIContextBinder::getCurrent()
    {
        // 컨텍스트의 주인은 ImGui 자신이다(이 모듈의 사본). 같은 값을 따로 들고 있으면 두 곳이 어긋날 수 있어 묻는다.
        return EditorUIContextBinder{ ImGui::GetCurrentContext(), ImPlot::GetCurrentContext() };
    }

    namespace
    {
        struct EditorUIDevCommandsInternal
        {
            static DevCommandResult runTheme( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                // 적용만 한다 — 설정 파일에 쓰지 않는다(테스트 · 시나리오가 사용자 설정을 바꾸지 않게). 대화상자에서 고르면 저장된다.
                if ( EditorThemeUtil::applyThemeByName( listArgument[0] ) == false )
                {
                    vector<string> listName;
                    EditorThemeUtil::listThemes( listName );
                    StringBuilder<constant::buffer::kMax512> replyBuilder;
                    replyBuilder.appendFormat( "unknown theme '%#' (", listArgument[0] );
                    for ( size_t nameIndex = 0; nameIndex < listName.size(); ++nameIndex )
                    {
                        if ( nameIndex > 0 )
                            replyBuilder.append( ", " );
                        replyBuilder.append( listName[nameIndex] );
                    }
                    replyBuilder.append( ')' );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "theme %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runLayoutSave( const vector<string>& listArgument )
            {
                const bool        bEditorActive     = editor::isEditorShellActive();
                EditorDockLayout* pDock             = bEditorActive ? editor::findSubsystem<EditorDockLayout>() : nullptr; // 선택: 셸이 도킹 배치를 알리기 전과 셸 없는 테스트 호스트에는 없다
                const bool        bSaveLayoutFailed = listArgument.size() != 1 || pDock == nullptr || pDock->saveNamedLayout( listArgument[0] ) == false;
                if ( bSaveLayoutFailed )
                    return DevCommandFailure::invalidArguments();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "saved layout %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runLayoutLoad( const vector<string>& listArgument )
            {
                const bool        bEditorActive     = editor::isEditorShellActive();
                EditorDockLayout* pDock             = bEditorActive ? editor::findSubsystem<EditorDockLayout>() : nullptr; // 선택: 셸이 도킹 배치를 알리기 전과 셸 없는 테스트 호스트에는 없다
                const bool        bLoadLayoutFailed = listArgument.size() != 1 || pDock == nullptr || pDock->requestLoadNamedLayout( listArgument[0] ) == false;
                if ( bLoadLayoutFailed )
                    return DevCommandFailure::invalidArguments();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "loading layout %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 패널을 열고 그 창을 앞으로 가져옵니다(같은 도크 영역의 탭이면 그 탭이 선택된다). 다음 프레임 시작에 적용됩니다. */
            static DevCommandResult runPanelFocus( const vector<string>& listArgument )
            {
                const bool         bEditorActive = editor::isEditorShellActive();
                const EditorPanel* pPanel        = ( listArgument.size() == 1 && bEditorActive ) ? editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( listArgument[0] ) : nullptr;
                if ( pPanel == nullptr )
                    return DevCommandFailure::invalidArguments();
                editor::getSubsystem<EditorWorkspaceSubsystem>().requestOpenPanelByID( listArgument[0] );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "focusing %#", pPanel->getPanelTitle() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runPanelFloat( const vector<string>& listArgument )
            {
                const bool         bEditorActive = editor::isEditorShellActive();
                const EditorPanel* pPanel        = ( listArgument.size() == 1 && bEditorActive ) ? editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( listArgument[0] ) : nullptr;
                if ( pPanel == nullptr )
                    return DevCommandFailure::invalidArguments();
                editor::getSubsystem<EditorWorkspaceSubsystem>().requestFloatPanelByID( listArgument[0] );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "floating %#", pPanel->getPanelTitle() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 인자의 id 가 문서 패널이면 그것을, 아니면 까닭을 담은 실패를 돌려줍니다(`panel.saveDocument` · `panel.reloadDocument`). */
            static expected<EditorDocumentPanelBase*, DevCommandFailure> findDocumentPanel( const vector<string>& listArgument )
            {
                const bool               bEditorActive = editor::isEditorShellActive();
                EditorPanel*             pPanel        = ( listArgument.size() == 1 && bEditorActive ) ? editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( listArgument[0] ) : nullptr;
                EditorDocumentPanelBase* pDocument     = pPanel != nullptr ? pPanel->asDocumentPanel() : nullptr;
                if ( pDocument == nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no document panel '%#'", listArgument.empty() ? string_view{} : string_view{ listArgument[0] } );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                return pDocument;
            }

            /**
             * @brief 문서 패널의 문서를 dirty 와 무관하게 저장합니다(Ctrl+S 는 dirty 일 때만 저장한다). 저장하지 못하면 실패입니다.
             * @details 저장 왕복 시나리오가 연 문서를 고치지 않고 저장해 정규 꼴로 만든 뒤, 다시 읽고(`panel.reloadDocument`) 또 저장해 바이트를 견준다(`asset.expectScratchUnchanged`).
             */
            static DevCommandResult runPanelSaveDocument( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return unexpected<DevCommandFailure>( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                if ( pDocument->saveDocumentAndClearDirty() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not save the document of '%#'", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "saved the document of %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 문서 패널의 문서를 dirty 와 무관하게 디스크에서 다시 읽습니다(`EditorDocumentPanelBase::reloadDocument`). */
            static DevCommandResult runPanelReloadDocument( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return unexpected<DevCommandFailure>( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                pDocument->reloadDocument();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "reloaded the document of %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 문서 패널의 되돌리기가 문서를 그대로 돌리는지 봅니다(`EditorDocumentPanelBase::validateUndoRoundTrip`, 되돌리기 전수 시나리오의 문서 패널 단계). 아니면 실패입니다. */
            static DevCommandResult runPanelExpectUndoRoundTrip( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return unexpected<DevCommandFailure>( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                const expected<void>           roundTrip = pDocument->validateUndoRoundTrip();
                if ( roundTrip.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "%#: %# (%#)", listArgument[0], roundTrip.error().message(), roundTrip.error().detail() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "undo restores the document of %#", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /**
             * @brief 문서 패널이 저장할 파일(`EditorDocumentPanelBase::collectFilesToSave`)의 글을 붙잡고 모두 읽기 전용으로 둡니다 — 버전 관리가 잠그지 않은 파일(git LFS lockable)을 흉내 낸다.
             * @details 패널이 내놓는 목록을 그대로 잠그므로 여러 파일을 쓰는 패널 · 연 경로가 없는 상태 문서도 같은 명령이다. 목록이 비면 확인할 것이 없어 실패다.
             *          잠금은 `EditorSaveFileLock` 가 쥐어 시나리오가 `panel.unlockSaveFiles` 전에 끊겨도(실패 · 시간 초과 · 창 닫힘 · 체인 다음 단계) 쓰기를 되돌린다.
             */
            static DevCommandResult runPanelLockSaveFiles( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return unexpected<DevCommandFailure>( document.error() );
                const EditorDocumentPanelBase* const pDocument = *document;
                vector<DiskPath>                     listPath;
                pDocument->collectFilesToSave( listPath );
                if ( listPath.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "'%#' has no file to save - open or edit its document first", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const expected<void> locked = EditorSaveFileLock::lock( listPath );
                if ( locked.has_value() == false )
                    return DevCommandFailure::make( AutomationStep::describeReason( locked.error() ) );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "locked %# file(s) of %#", listPath.size(), listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 문서 패널 저장이 거절되면(`saveDocumentAndClearDirty` 가 false) 성공입니다 — 잠근 파일 앞에서 쓰지 않고 알렸는지 본다(알림 · 로그는 시나리오가 따로 본다). */
            static DevCommandResult runPanelExpectSaveRefused( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return unexpected<DevCommandFailure>( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                if ( pDocument->saveDocumentAndClearDirty() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "the document of '%#' was saved over locked files", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "the save of %# was refused", listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `panel.lockSaveFiles` 로 잠근 파일의 쓰기를 다시 허락하고, 글이 그대로인지(없던 파일은 여전히 없는지) 견줍니다. 하나라도 바뀌었으면 실패입니다. */
            static DevCommandResult runPanelUnlockSaveFiles( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                {
                    const optional<AbsolutePath> changedPath = EditorSaveFileLock::unlock();
                    if ( changedPath.has_value() )
                    {
                        StringBuilder<constant::buffer::kMax256> replyBuilder;
                        replyBuilder.appendFormat( "'%#' changed while it was locked", changedPath->str() );
                        return DevCommandFailure::make( replyBuilder.view() );
                    }
                }
                return DevCommandReply::ok( "unlocked and unchanged" );
            }

            static DevCommandResult runPanelClose( const vector<string>& listArgument )
            {
                const bool bEditorActive     = editor::isEditorShellActive();
                const bool bClosePanelFailed = listArgument.size() != 1 || bEditorActive == false || editor::getSubsystem<EditorPanelRegistrySubsystem>().setPanelOpen( listArgument[0], false ) == false;
                if ( bClosePanelFailed )
                    return DevCommandFailure::invalidArguments();
                const EditorPanel*                       pPanel = editor::getSubsystem<EditorPanelRegistrySubsystem>().findPanelByID( listArgument[0] );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "%#%#", ( pPanel != nullptr && pPanel->isOpen() ? "waiting for the close confirmation of " : "closed " ), listArgument[0] );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief 핵심(Core)이 아닌 패널(도구 · 커스텀 · 에디터 확장)을 닫고 새 인스턴스로 바꿉니다 — 새 에디터 세션의 패널 상태로 돌립니다(시나리오 체인의 초기화가 쓴다). */
            static DevCommandResult runPanelResetOptional( const vector<string>& listArgument )
            {
                const bool bEditorActive = editor::isEditorShellActive();
                if ( listArgument.empty() == false || bEditorActive == false )
                    return DevCommandFailure::invalidArguments();
                const uint32                             resetCount = editor::getSubsystem<EditorPanelRegistrySubsystem>().resetOptionalPanels();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "reset %# optional panel(s)", resetCount );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runLayoutReset( const vector<string>& listArgument )
            {
                const bool        bEditorActive = editor::isEditorShellActive();
                EditorDockLayout* pDock         = bEditorActive ? editor::findSubsystem<EditorDockLayout>() : nullptr; // 선택: 셸이 도킹 배치를 알리기 전과 셸 없는 테스트 호스트에는 없다
                if ( listArgument.empty() == false || pDock == nullptr )
                    return DevCommandFailure::invalidArguments();
                pDock->requestResetDefault();
                return DevCommandReply::ok( "resetting to the default layout" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( Theme, "editor.theme", "editor.theme <name>", "Apply an editor theme token set (Content/editor/theme/<name>.tokens.json) for this session",
                    &EditorUIDevCommandsInternal::runTheme );
    SW_DEV_COMMAND( LayoutSave, "layout.save", "layout.save <name>", "Save the dock layout and panel visibility under a name",
                    &EditorUIDevCommandsInternal::runLayoutSave );
    SW_DEV_COMMAND( LayoutLoad, "layout.load", "layout.load <name>", "Load a named layout on the next frame", &EditorUIDevCommandsInternal::runLayoutLoad );
    SW_DEV_COMMAND( PanelFocus, "panel.focus", "panel.focus <panelID>", "Open a panel and bring its window (its tab) to the front on the next frame",
                    &EditorUIDevCommandsInternal::runPanelFocus );
    SW_DEV_COMMAND( PanelFloat, "panel.float", "panel.float <panelID>",
                    "Undock an open panel and move it outside the main window on the next frame - it becomes its own OS window (an ImGui platform viewport)",
                    &EditorUIDevCommandsInternal::runPanelFloat );
    SW_DEV_COMMAND( PanelClose, "panel.close", "panel.close <panelID>", "Close a panel", &EditorUIDevCommandsInternal::runPanelClose );
    SW_DEV_COMMAND( PanelSaveDocument, "panel.saveDocument", "panel.saveDocument <panelID>", "Save the document of a document panel whether or not it has unsaved edits (save round trips)",
                    &EditorUIDevCommandsInternal::runPanelSaveDocument );
    SW_DEV_COMMAND( PanelLockSaveFiles, "panel.lockSaveFiles", "panel.lockSaveFiles <panelID>",
                    "Remember the text of every file a document panel would save and make them read-only, like files not checked out (undo with panel.unlockSaveFiles)",
                    &EditorUIDevCommandsInternal::runPanelLockSaveFiles );
    SW_DEV_COMMAND( PanelExpectSaveRefused, "panel.expectSaveRefused", "panel.expectSaveRefused <panelID>",
                    "Fail unless saving the document of a document panel is refused (its files are locked)", &EditorUIDevCommandsInternal::runPanelExpectSaveRefused );
    SW_DEV_COMMAND( PanelUnlockSaveFiles, "panel.unlockSaveFiles", "panel.unlockSaveFiles",
                    "Make the files panel.lockSaveFiles locked writable again and fail if any of them changed while locked", &EditorUIDevCommandsInternal::runPanelUnlockSaveFiles );
    SW_DEV_COMMAND( PanelExpectUndoRoundTrip, "panel.expectUndoRoundTrip", "panel.expectUndoRoundTrip <panelID>",
                    "Fail unless applying the document text of a document panel the way undo does and capturing it again gives the same text (undo coverage)",
                    &EditorUIDevCommandsInternal::runPanelExpectUndoRoundTrip );
    SW_DEV_COMMAND( PanelReloadDocument, "panel.reloadDocument", "panel.reloadDocument <panelID>", "Read the document of a document panel again from disk, dropping unsaved edits (save round trips)",
                    &EditorUIDevCommandsInternal::runPanelReloadDocument );
    SW_DEV_COMMAND( PanelResetOptional, "panel.resetOptional", "panel.resetOptional",
                    "Close every panel that is not a core panel (tools, custom and extension panels) and replace it with a new instance, as in a new editor session",
                    &EditorUIDevCommandsInternal::runPanelResetOptional );
    SW_DEV_COMMAND( LayoutReset, "layout.reset", "layout.reset", "Reset the dock layout to the default editor layout on the next frame (scenarios that click by position)",
                    &EditorUIDevCommandsInternal::runLayoutReset );

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_EDITOR_EXTENSION_KIND( EditorUIBinderRegistration )
} // namespace sw::editor
