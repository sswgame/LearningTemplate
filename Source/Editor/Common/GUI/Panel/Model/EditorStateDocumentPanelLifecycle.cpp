// 상태 문서 패널의 상태 글 되돌리기와 자동 저장 사본 · 복원입니다(ImGui 없음).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Common/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Common/Commands/Scene/EditorAutosaveCommands.h"
#include "Editor/Common/GUI/Panel/EditorStateDocumentPanel.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/Undo/EditorStateTextHistory.h"

#include "Engine/Data/Content/ContentHash.h"

namespace sw::editor
{
    EditorStateDocumentPanel::EditorStateDocumentPanel( EditorPanelSize initialSize )
        : EditorDocumentPanelBase{ initialSize }
        , _mapCopyTextHash{}
        , _pStateHistory{}
    {
    }

    EditorStateDocumentPanel::~EditorStateDocumentPanel() = default;

    EditorStateTextHistory& EditorStateDocumentPanel::getStateHistory()
    {
        if ( _pStateHistory == nullptr )
        {
            _pStateHistory = make_unique<EditorStateTextHistory>( getDocumentCommandStack(), SW_DELEGATE_LAMBDA( EditorStateTextHistory::InteractionDelegate, []()
            { return EditorWidgets::getEditInteraction(); } ) );
        }
        return *_pStateHistory;
    }

    DocumentAutosaveResult EditorStateDocumentPanel::takeAutosaveCopies( vector<EditorDocumentAutosaveEntry>& inoutListEntry )
    {
        vector<DiskPath> listPath;
        if ( isDocumentDirty() )
            collectFilesToSave( listPath );
        removeStaleCopies( listPath );
        DocumentAutosaveResult result = DocumentAutosaveResult::Nothing;
        for ( const DiskPath& path : listPath )
        {
            expected<string> text = makeFileText( path );
            if ( text.has_value() == false )
            {
                SW_LOG_WARNING_ID( "EditorStateDocumentPanel.CopyTextFailed", "Autosave: %# has no copy of %# - %#", getPanelTitle(), path.str(), text.error() );
                continue;
            }
            const uint64 textHash = ContentHash::computeBytesHash( reinterpret_cast<const uint8*>( text->data() ), text->size() );
            string       fileID   = EditorDocumentAutosaveEntry::makeFileID( path.str() );
            const auto   copied   = _mapCopyTextHash.find( fileID );
            if ( copied != _mapCopyTextHash.end() && copied->second == textHash )
                continue;
            EditorDocumentAutosaveEntry entry{};
            entry._documentPath = std::move( fileID );
            entry._text         = std::move( *text );
            entry._textHash     = textHash;
            inoutListEntry.push_back( std::move( entry ) );
            result = DocumentAutosaveResult::Ready;
        }
        return result;
    }

    void EditorStateDocumentPanel::confirmAutosaveCopy( string_view documentPath, uint64 textHash )
    {
        // 깨끗해진 뒤에 온 확정도 받는다 — 워커가 그 뒤에 쓴 사본을 다음 `removeStaleCopies` 가 지운다.
        _mapCopyTextHash[string{ documentPath }] = textHash;
    }

    void EditorStateDocumentPanel::flushDocumentInteraction()
    {
        if ( _pStateHistory != nullptr )
            _pStateHistory->flush(); // 놓은 편집을 한 단계로 올린다
        string_view documentPath;
        string_view text;
        if ( EditorAutosaveCommands::peekPendingDocumentRestore( documentPath, text ) )
        {
            const optional<AbsolutePath> filePath = EditorDocumentAutosaveEntry::resolveFileID( documentPath );
            if ( filePath.has_value() && isEditingFile( *filePath ) )
            {
                const string fileID{ documentPath };
                string       takenText;
                if ( applyFileText( *filePath, string{ text } ) )
                {
                    (void)EditorAutosaveCommands::takePendingDocumentRestore( fileID, takenText ); // 방금 본 청이다 — 사본과 후보를 지운다
                    markDocumentDirty();
                }
                else
                {
                    EditorAutosaveCommands::cancelPendingDocumentRestore(); // 청만 거둔다 — 사본은 복구 창에 남는다(프레임마다 다시 읽지 않게)
                    SW_LOG_WARNING_ID( "EditorStateDocumentPanel.CopyNotApplied", "Autosave: the copy of %# could not be applied to %#", fileID, getPanelTitle() );
                }
            }
        }
        if ( isDocumentDirty() == false )
            removeStaleCopies( {} );
    }

    void EditorStateDocumentPanel::removeStaleCopies( const vector<DiskPath>& listPath )
    {
        vector<string> listKeptID;
        for ( const DiskPath& path : listPath )
        {
            listKeptID.push_back( EditorDocumentAutosaveEntry::makeFileID( path.str() ) );
        }
        vector<string> listStale;
        for ( const auto& [fileID, textHash] : _mapCopyTextHash )
        {
            if ( VectorUtil::contains( listKeptID, fileID ) == false )
                listStale.push_back( fileID );
        }
        for ( const string& fileID : listStale )
        {
            EditorDocumentAutosaveEntry::remove( EditorAutosaveCommands::getSessionFolder(), fileID );
            _mapCopyTextHash.erase( fileID );
        }
    }
} // namespace sw::editor
