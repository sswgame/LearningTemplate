#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorDocumentPanelBase.h"

#include "Core/Container/vector.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/EditorDocument.h"
#include "Editor/Common/Workspace/Undo/EditorUndoCommands.h"
#include "Editor/Common/Workspace/Undo/EditorUndoHistorySubsystem.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    EditorDocumentPanelBase::EditorDocumentPanelBase( EditorPanelSize initialSize )
        : EditorPanel{ EditorPanelOpenState::Closed, initialSize }
        , _bConfirmClose{ SW_FALSE }
        , _lastCaptureMicroseconds{ 0 }
        , _pDocument{ make_unique<EditorDocument>( EditorUndoHistorySubsystem::readConfiguredLimit( getEditorToolDefaults() ) ) }
    {
    }

    EditorDocumentPanelBase::~EditorDocumentPanelBase() = default;

    bool EditorDocumentPanelBase::isDocumentDirty() const
    {
        return getEditorDocument().isUnsaved() || hasUnsavedEditsOutsideStack();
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
        return EditorUndoCommands::canUndo( getEditorDocument().getStack() );
    }

    bool EditorDocumentPanelBase::canRedoDocument() const
    {
        return EditorUndoCommands::canRedo( getEditorDocument().getStack() );
    }

    bool EditorDocumentPanelBase::undoDocument()
    {
        return EditorUndoCommands::undo( getEditorDocument().getStack() ); // Ctrl+Z 와 같은 입구(편집 잠금)
    }

    bool EditorDocumentPanelBase::redoDocument()
    {
        return EditorUndoCommands::redo( getEditorDocument().getStack() );
    }

    void EditorDocumentPanelBase::drawUndoRedoButtons( const utf8* pMarkPrefix, bool bSameLineIfFits )
    {
        // 패널마다 단추를 따로 적으면 글 키 · 표지 · 켜짐 조건이 패널마다 갈린다(글 키 넷 · 표지 꼴 다섯이었다).
        if ( bSameLineIfFits )
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Undo" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( canUndoDocument() == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Undo" ) } ) )
            {
                SW_LOG_INFO_ID( "EditorDocumentPanel.UndoButton", "%# undo", pMarkPrefix );
                (void)undoDocument(); // 기록이 있을 때만 켜져 있다
            }
        }
        EditorAutomationMarks::recordFormat( "%#.undo", pMarkPrefix );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Redo" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( canRedoDocument() == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdVerb", "Redo" ) } ) )
            {
                SW_LOG_INFO_ID( "EditorDocumentPanel.RedoButton", "%# redo", pMarkPrefix );
                (void)redoDocument();
            }
        }
        EditorAutomationMarks::recordFormat( "%#.redo", pMarkPrefix );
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
        vector<DiskPath> listPath;
        collectFilesToSave( listPath );
        AssetWriter& writer = getAssetWriter();
        if ( writer.validateSave( listPath ) == false || saveDocument( writer ) == false )
            return false;
        for ( const DiskPath& path : listPath )
        {
            writer.capture( path );
        }
        clearDocumentDirty();
        onDocumentSaved();
        return true;
    }

    void EditorDocumentPanelBase::captureDiskBaseline()
    {
        vector<DiskPath> listPath;
        collectFilesToSave( listPath );
        for ( const DiskPath& path : listPath )
        {
            getAssetWriter().capture( path );
        }
    }

    void EditorDocumentPanelBase::applyCloseChoice( EditorUnsavedChoice choice )
    {
        if ( choice == EditorUnsavedChoice::None )
            return;
        _bConfirmClose = SW_FALSE;
        if ( EditorSessionPolicy::shouldSaveBeforeAction( choice ) && saveDocumentAndClearDirty() == false )
            return;
        if ( EditorSessionPolicy::shouldClearDirtyWithoutSave( choice ) )
            discardDirtyDocument();
        if ( EditorSessionPolicy::shouldProceedWithAction( choice ) )
            closeNow();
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
        constexpr const utf8* kPopupID = "##UnsavedPanelClose";
        const EditorIDScope   idScope( this ); // 확인이 여러 패널에 동시에 걸릴 수 있다(최대화 · 레이아웃 불러오기)
        if ( ImGui::IsPopupOpen( kPopupID ) == false )
            EditorInputGUI::openPopup( kPopupID );
        applyCloseChoice( EditorWidgets::drawUnsavedChangesModal( kPopupID, SW_LOCKEY( "EdText", "DocumentHasUnsavedChangesCloseAnyway" ) ) );
    }
} // namespace sw::editor
