#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorDocumentPanelBase.h"

#include "Core/Container/vector.h"

#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/Model/EditorDocumentPanelViewModel.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"

namespace sw::editor
{
    EditorDocumentPanelBase::EditorDocumentPanelBase( EditorTextExtent initialSize )
        : EditorPanel{ EditorPanelOpenState::Closed, initialSize }
        , _bConfirmClose{ SW_FALSE }
        , _pDocument{ EditorDocumentPanelViewModel::makeDocument() }
    {
        // 글로 되돌리는 문서가 쓴다. 세션 문서를 쓰는 패널(`getEditorDocument` 재정의)은 이 문서의 기록을 쓰지 않는다.
        _pDocument->getTextHistory().bindBaseline( SW_DELEGATE_LAMBDA( UndoRecorder::InteractionDelegate, []()
        { return EditorWidgets::getEditInteraction(); } ) );
    }

    EditorDocumentPanelBase::~EditorDocumentPanelBase() = default;

    bool EditorDocumentPanelBase::isDocumentDirty() const
    {
        return getEditorDocument().isUnsaved() || hasUnsavedEditsOutsideStack();
    }

    uint64 EditorDocumentPanelBase::getLastCaptureMicroseconds() const
    {
        return getEditorDocument().getLastCaptureMicroseconds();
    }

    CommandStack* EditorDocumentPanelBase::findPanelCommandStack()
    {
        return &getEditorDocument().getStack();
    }

    CommandStack& EditorDocumentPanelBase::getDocumentCommandStack()
    {
        return getEditorDocument().getStack();
    }

    bool EditorDocumentPanelBase::canUndoDocument() const
    {
        return getEditorDocument().canUndo();
    }

    bool EditorDocumentPanelBase::canRedoDocument() const
    {
        return getEditorDocument().canRedo();
    }

    bool EditorDocumentPanelBase::undoDocument()
    {
        return getEditorDocument().undo();
    }

    bool EditorDocumentPanelBase::redoDocument()
    {
        return getEditorDocument().redo();
    }

    void EditorDocumentPanelBase::drawUndoRedoButtons( const utf8* pMarkPrefix, bool bSameLineIfFits )
    {
        // 패널마다 단추를 따로 적으면 글 키 · 표지 · 켜짐 조건이 패널마다 갈린다(글 키 넷 · 표지 꼴 다섯이었다).
        {
            const ScopedEditorChrome        disabledScope = EditorChrome::beginDisabled( canUndoDocument() == false );
            const EditorWidgets::ButtonDesc undoDesc{ EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Undo" ) };
            const bool                      bUndo = bSameLineIfFits ? EditorWidgets::drawInlineButton( undoDesc ) : EditorWidgets::drawButton( undoDesc );
            if ( bUndo )
            {
                SW_LOG_INFO_ID( "EditorDocumentPanel.UndoButton", "%# undo", pMarkPrefix );
                (void)undoDocument(); // 기록이 있을 때만 켜져 있다
            }
        }
        EditorAutomationTags::recordFormat( "%#.undo", pMarkPrefix );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( canRedoDocument() == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Redo" ) } ) )
            {
                SW_LOG_INFO_ID( "EditorDocumentPanel.RedoButton", "%# redo", pMarkPrefix );
                (void)redoDocument();
            }
        }
        EditorAutomationTags::recordFormat( "%#.redo", pMarkPrefix );
    }

    AssetWriter& EditorDocumentPanelBase::getAssetWriter()
    {
        return getEditorDocument().getWriter();
    }

    void EditorDocumentPanelBase::markDocumentDirty()
    {
        getEditorDocument().markUnsaved();
    }

    void EditorDocumentPanelBase::clearDocumentDirty()
    {
        getEditorDocument().markSaved();
    }

    bool EditorDocumentPanelBase::saveDocumentAndClearDirty()
    {
        if ( prepareDocumentForSave() == false || canSaveDocument() == false )
            return false;
        // 저장이 쓸 파일을 패널이 내놓고 여기서 하나씩 본다 — 문서 하나가 여러 파일을 쓰거나(데이터 테이블) 연 경로가 없는 문서(프로젝트 설정)도 같은 확인을 지난다.
        // 쓴 파일의 새 기준은 문(`AssetWriter`)이 쓰면서 적는다. 여기서 목록을 다시 재면 이번에 쓰지 않은 파일의 바깥 변경까지 기준이 된다.
        vector<DiskPath> listPath;
        collectFilesToSave( listPath );
        AssetWriter& writer = getAssetWriter();
        if ( writer.validateSave( listPath ) == false || saveDocument( writer ) == false )
            return false;
        clearDocumentDirty();
        onDocumentSaved();
        return true;
    }

    DocumentAutosaveResult EditorDocumentPanelBase::takeAutosaveCopies( vector<EditorDocumentAutosaveEntry>& inoutListEntry )
    {
        EditorDocument&                document = getEditorDocument();
        vector<EditorDocumentFileText> listFile;
        if ( isDocumentDirty() )
        {
            if ( document.getTextHistory().isHolding() || EditorWidgets::getEditInteraction() == EditInteraction::Continuous )
                return DocumentAutosaveResult::Deferred; // 끄는 중간 상태를 사본으로 두지 않는다 — 다음 프레임에 다시 묻는다
            collectFileTexts( listFile );
        }
        const bool bTaken = EditorDocumentPanelViewModel::takeCopies( document, std::move( listFile ), inoutListEntry );
        return bTaken ? DocumentAutosaveResult::Ready : DocumentAutosaveResult::Nothing;
    }

    void EditorDocumentPanelBase::confirmAutosaveCopy( string_view documentPath, uint64 textHash )
    {
        getEditorDocument().confirmCopy( documentPath, textHash );
    }

    void EditorDocumentPanelBase::flushDocumentInteraction()
    {
        EditorDocument& document = getEditorDocument();
        document.getTextHistory().flush();
        if ( isDocumentDirty() == false )
            EditorDocumentPanelViewModel::removeStaleCopies( document, {} );
    }

    void EditorDocumentPanelBase::applyCloseChoice( EditorUnsavedChoice choice )
    {
        if ( choice == EditorUnsavedChoice::None )
            return;
        _bConfirmClose = SW_FALSE;
        (void)EditorSessionPolicy::applyUnsavedChoice(
            choice, [this]
        { return saveDocumentAndClearDirty(); }, [this]
        { discardDirtyDocument(); }, [this]
        { closeNow(); } );
    }

    bool EditorDocumentPanelBase::beginCloseConfirmIfNeeded()
    {
        if ( isDocumentDirty() == false || shouldAskBeforeClose() == false )
            return false;
        _bConfirmClose = SW_TRUE;
        return true;
    }

    void EditorDocumentPanelBase::drawCloseConfirm()
    {
        const ScopedEditorID idScope( this ); // 확인이 여러 패널에 동시에 걸릴 수 있다(최대화 · 레이아웃 불러오기)
        applyCloseChoice( EditorWidgets::drawUnsavedChangesModal( "##UnsavedPanelClose", SW_LOCKEY( "EdText", "DocumentHasUnsavedChangesCloseAnyway" ) ) );
    }
} // namespace sw::editor
