#include "pch.h"

#include "Editor/Shell/GUI/EditorUIContextBinder.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Commands/Asset/EditorAssetSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"

#include <imgui.h>
#include <implot.h>

namespace sw::editor
{
    void EditorUIContextBinder::publish( const EditorUIContextBinder& state )
    {
        using BinderRegistry = NamedEntryRegistry<Registration>;
        for ( uint32 index = 0; index < BinderRegistry::getCount(); ++index )
        {
            const Registration& registration = BinderRegistry::getAt( index );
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
        struct EditorUIContextBinderInternal
        {
            /** @brief id 의 패널입니다. 셸이 없거나 그 id 가 없으면 nullptr 입니다. */
            static EditorPanel* findPanel( const string& panelID )
            {
                EditorPanelCollectionSubsystem* const pPanels = editor::EditorSubsystem::findSubsystem<EditorPanelCollectionSubsystem>();
                return pPanels != nullptr ? pPanels->findPanelByID( panelID ) : nullptr;
            }

            static DevCommandResult runTheme( const vector<string>& listArgument )
            {
                // 적용만 한다 — 설정 파일에 쓰지 않는다(테스트 · 시나리오가 사용자 설정을 바꾸지 않게). 대화상자에서 고르면 저장된다.
                if ( EditorThemeUtil::applyThemeByName( listArgument[0] ) == false )
                {
                    vector<string> listName;
                    EditorThemeUtil::listThemes( listName );
                    return DevCommandFailure::makeFormat( "unknown theme '%#' (%#)", listArgument[0], StringUtil::join( listName, ", " ) );
                }
                return DevCommandReply::okFormat( "theme %#", listArgument[0] );
            }

            static DevCommandResult runLayoutSave( const vector<string>& listArgument )
            {
                EditorDockLayout* pDock             = editor::EditorSubsystem::findSubsystem<EditorDockLayout>(); // 셸이 배치를 알리기 전 · 셸 없는 테스트 호스트에는 없다
                const bool        bSaveLayoutFailed = pDock == nullptr || pDock->saveNamedLayout( listArgument[0] ) == false;
                if ( bSaveLayoutFailed )
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::okFormat( "saved layout %#", listArgument[0] );
            }

            static DevCommandResult runLayoutLoad( const vector<string>& listArgument )
            {
                EditorDockLayout* pDock             = editor::EditorSubsystem::findSubsystem<EditorDockLayout>();
                const bool        bLoadLayoutFailed = pDock == nullptr || pDock->requestLoadNamedLayout( listArgument[0] ) == false;
                if ( bLoadLayoutFailed )
                    return DevCommandFailure::invalidArguments();
                return DevCommandReply::okFormat( "loading layout %#", listArgument[0] );
            }

            /** @brief 패널을 열고 그 창을 앞으로 가져옵니다(같은 도크 영역의 탭이면 그 탭이 선택된다). 다음 프레임 시작에 적용됩니다. */
            static DevCommandResult runPanelFocus( const vector<string>& listArgument )
            {
                const EditorPanel* pPanel = findPanel( listArgument[0] );
                if ( pPanel == nullptr )
                    return DevCommandFailure::invalidArguments();
                editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestOpenPanelByID( listArgument[0] );
                return DevCommandReply::okFormat( "focusing %#", pPanel->getPanelTitle() );
            }

            static DevCommandResult runPanelFloat( const vector<string>& listArgument )
            {
                const EditorPanel* pPanel = findPanel( listArgument[0] );
                if ( pPanel == nullptr )
                    return DevCommandFailure::invalidArguments();
                editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestFloatPanelByID( listArgument[0] );
                return DevCommandReply::okFormat( "floating %#", pPanel->getPanelTitle() );
            }

            /** @brief 인자의 id 가 문서 패널이면 그것을, 아니면 까닭을 담은 실패를 돌려줍니다(`panel.saveDocument` · `panel.reloadDocument`). */
            static expected<EditorDocumentPanelBase*, DevCommandFailure> findDocumentPanel( const vector<string>& listArgument )
            {
                EditorPanel*             pPanel    = findPanel( listArgument[0] );
                EditorDocumentPanelBase* pDocument = pPanel != nullptr ? pPanel->asDocumentPanel() : nullptr;
                if ( pDocument == nullptr )
                    return DevCommandFailure::makeFormat( "no document panel '%#'", listArgument[0] );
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
                    return DevCommandFailure::make( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                if ( pDocument->saveDocumentAndClearDirty() == false )
                    return DevCommandFailure::makeFormat( "could not save the document of '%#'", listArgument[0] );
                return DevCommandReply::okFormat( "saved the document of %#", listArgument[0] );
            }

            /** @brief 문서 패널의 문서를 dirty 와 무관하게 디스크에서 다시 읽습니다(`EditorDocumentPanelBase::revertDocumentAndClearDirty`). */
            static DevCommandResult runPanelReloadDocument( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return DevCommandFailure::make( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                pDocument->revertDocumentAndClearDirty();
                return DevCommandReply::okFormat( "reloaded the document of %#", listArgument[0] );
            }

            /** @brief 문서 패널의 되돌리기가 문서를 그대로 돌리는지 봅니다(`EditorDocumentPanelBase::validateUndoRoundTrip`, 되돌리기 전수 시나리오의 문서 패널 단계). 아니면 실패입니다. */
            static DevCommandResult runPanelExpectUndoRoundTrip( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return DevCommandFailure::make( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                const expected<void>           roundTrip = pDocument->validateUndoRoundTrip();
                if ( roundTrip.has_value() == false )
                    return DevCommandFailure::makeFormat( "%#: %#", listArgument[0], roundTrip.error() );
                return DevCommandReply::okFormat( "undo restores the document of %#", listArgument[0] );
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
                    return DevCommandFailure::make( document.error() );
                const EditorDocumentPanelBase* const pDocument = *document;
                vector<DiskPath>                     listPath;
                pDocument->collectFilesToSave( listPath );
                if ( listPath.empty() )
                    return DevCommandFailure::makeFormat( "'%#' has no file to save - open or edit its document first", listArgument[0] );
                const expected<void> locked = editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>().getSaveFileLock().lock( listPath );
                if ( locked.has_value() == false )
                    return DevCommandFailure::make( locked.error() );
                return DevCommandReply::okFormat( "locked %# file(s) of %#", listPath.size(), listArgument[0] );
            }

            /** @brief 문서 패널 저장이 거절되면(`saveDocumentAndClearDirty` 가 false) 성공입니다 — 잠근 파일 앞에서 쓰지 않고 알렸는지 본다(알림 · 로그는 시나리오가 따로 본다). */
            static DevCommandResult runPanelExpectSaveRefused( const vector<string>& listArgument )
            {
                const expected<EditorDocumentPanelBase*, DevCommandFailure> document = findDocumentPanel( listArgument );
                if ( document.has_value() == false )
                    return DevCommandFailure::make( document.error() );
                EditorDocumentPanelBase* const pDocument = *document;
                if ( pDocument->saveDocumentAndClearDirty() )
                    return DevCommandFailure::makeFormat( "the document of '%#' was saved over locked files", listArgument[0] );
                return DevCommandReply::okFormat( "the save of %# was refused", listArgument[0] );
            }

            /** @brief `panel.lockSaveFiles` 로 잠근 파일의 쓰기를 다시 허락하고, 글이 그대로인지(없던 파일은 여전히 없는지) 견줍니다. 하나라도 바뀌었으면 실패입니다. */
            static DevCommandResult runPanelUnlockSaveFiles( const vector<string>& /*listArgument*/ )
            {
                const optional<AbsolutePath> changedPath = editor::EditorSubsystem::getSubsystem<EditorAssetSubsystem>().getSaveFileLock().unlock();
                if ( changedPath.has_value() )
                    return DevCommandFailure::makeFormat( "'%#' changed while it was locked", changedPath->str() );
                return DevCommandReply::ok( "unlocked and unchanged" );
            }

            static DevCommandResult runPanelClose( const vector<string>& listArgument )
            {
                EditorPanelCollectionSubsystem* const pPanels           = editor::EditorSubsystem::findSubsystem<EditorPanelCollectionSubsystem>();
                const bool                            bClosePanelFailed = pPanels == nullptr || pPanels->setPanelOpen( listArgument[0], false ) == false;
                if ( bClosePanelFailed )
                    return DevCommandFailure::invalidArguments();
                const EditorPanel* pPanel = pPanels->findPanelByID( listArgument[0] );
                return DevCommandReply::okFormat( "%#%#", ( pPanel != nullptr && pPanel->isOpen() ? "waiting for the close confirmation of " : "closed " ), listArgument[0] );
            }

            /** @brief 핵심(Core)이 아닌 패널(도구 · 커스텀 · 에디터 확장)을 닫고 새 인스턴스로 바꿉니다 — 새 에디터 세션의 패널 상태로 돌립니다(시나리오 체인의 초기화가 쓴다). */
            static DevCommandResult runPanelResetOptional( const vector<string>& /*listArgument*/ )
            {
                EditorPanelCollectionSubsystem* const pPanels = editor::EditorSubsystem::findSubsystem<EditorPanelCollectionSubsystem>();
                if ( pPanels == nullptr )
                    return DevCommandFailure::invalidArguments();
                const uint32 resetCount = pPanels->resetOptionalPanels();
                return DevCommandReply::okFormat( "reset %# optional panel(s)", resetCount );
            }

            static DevCommandResult runLayoutReset( const vector<string>& /*listArgument*/ )
            {
                EditorDockLayout* pDock = editor::EditorSubsystem::findSubsystem<EditorDockLayout>();
                if ( pDock == nullptr )
                    return DevCommandFailure::invalidArguments();
                pDock->requestResetDefault();
                return DevCommandReply::ok( "resetting to the default layout" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( Theme, "editor.theme", "editor.theme <name>", "Apply an editor theme token set (Content/editor/resource/theme/<name>.tokens.json) for this session",
                    &EditorUIContextBinderInternal::runTheme );
    SW_DEV_COMMAND( LayoutSave, "layout.save", "layout.save <name>", "Save the dock layout and panel visibility under a name",
                    &EditorUIContextBinderInternal::runLayoutSave );
    SW_DEV_COMMAND( LayoutLoad, "layout.load", "layout.load <name>", "Load a named layout on the next frame", &EditorUIContextBinderInternal::runLayoutLoad );
    SW_DEV_COMMAND( PanelFocus, "panel.focus", "panel.focus <panelID>", "Open a panel and bring its window (its tab) to the front on the next frame",
                    &EditorUIContextBinderInternal::runPanelFocus );
    SW_DEV_COMMAND( PanelFloat, "panel.float", "panel.float <panelID>",
                    "Undock an open panel and move it outside the main window on the next frame - it becomes its own OS window (an ImGui platform viewport)",
                    &EditorUIContextBinderInternal::runPanelFloat );
    SW_DEV_COMMAND( PanelClose, "panel.close", "panel.close <panelID>", "Close a panel", &EditorUIContextBinderInternal::runPanelClose );
    SW_DEV_COMMAND( PanelSaveDocument, "panel.saveDocument", "panel.saveDocument <panelID>", "Save the document of a document panel whether or not it has unsaved edits (save round trips)",
                    &EditorUIContextBinderInternal::runPanelSaveDocument );
    SW_DEV_COMMAND( PanelLockSaveFiles, "panel.lockSaveFiles", "panel.lockSaveFiles <panelID>",
                    "Remember the text of every file a document panel would save and make them read-only, like files not checked out (undo with panel.unlockSaveFiles)",
                    &EditorUIContextBinderInternal::runPanelLockSaveFiles );
    SW_DEV_COMMAND( PanelExpectSaveRefused, "panel.expectSaveRefused", "panel.expectSaveRefused <panelID>",
                    "Fail unless saving the document of a document panel is refused (its files are locked)", &EditorUIContextBinderInternal::runPanelExpectSaveRefused );
    SW_DEV_COMMAND( PanelUnlockSaveFiles, "panel.unlockSaveFiles", "panel.unlockSaveFiles",
                    "Make the files panel.lockSaveFiles locked writable again and fail if any of them changed while locked", &EditorUIContextBinderInternal::runPanelUnlockSaveFiles );
    SW_DEV_COMMAND( PanelExpectUndoRoundTrip, "panel.expectUndoRoundTrip", "panel.expectUndoRoundTrip <panelID>",
                    "Fail unless applying the document text of a document panel the way undo does and capturing it again gives the same text (undo coverage)",
                    &EditorUIContextBinderInternal::runPanelExpectUndoRoundTrip );
    SW_DEV_COMMAND( PanelReloadDocument, "panel.reloadDocument", "panel.reloadDocument <panelID>", "Read the document of a document panel again from disk, dropping unsaved edits (save round trips)",
                    &EditorUIContextBinderInternal::runPanelReloadDocument );
    SW_DEV_COMMAND( PanelResetOptional, "panel.resetOptional", "panel.resetOptional",
                    "Close every panel that is not a core panel (tools, custom and extension panels) and replace it with a new instance, as in a new editor session",
                    &EditorUIContextBinderInternal::runPanelResetOptional );
    SW_DEV_COMMAND( LayoutReset, "layout.reset", "layout.reset", "Reset the dock layout to the default editor layout on the next frame (scenarios that click by position)",
                    &EditorUIContextBinderInternal::runLayoutReset );

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorUIContextBinder::Registration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
