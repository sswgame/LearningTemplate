#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorStateDocumentPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveCommands.h"
#include "Editor/Base/Workspace/Undo/EditorStateTextHistory.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Data/Content/ContentHash.h"

namespace sw::editor
{
    EditorStateDocumentPanel::EditorStateDocumentPanel( EditorPanelSize initialSize )
        : EditorDocumentPanelBase{ initialSize }
        , _copyTextHashMap{}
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

    DocumentAutosaveResult EditorStateDocumentPanel::takeAutosaveCopies( vector<EditorDocumentAutosaveEntry>& inoutEntries )
    {
        vector<DiskPath> paths;
        if ( isDocumentDirty() )
            collectFilesToSave( paths );
        removeStaleCopies( paths );
        DocumentAutosaveResult result = DocumentAutosaveResult::Nothing;
        for ( const DiskPath& path : paths )
        {
            expected<string> text = makeFileText( path );
            if ( text.has_value() == false )
            {
                SW_LOG_WARNING_ID( "EditorStateDocumentPanel.CopyTextFailed", "Autosave: %# has no copy of %# - %#", getPanelTitle(), path.str(), text.error() );
                continue;
            }
            const uint64 textHash = ContentHash::computeBytesHash( reinterpret_cast<const uint8*>( text->data() ), text->size() );
            string       fileID   = EditorDocumentAutosaveEntry::makeFileID( path.str() );
            const auto   copied   = _copyTextHashMap.find( fileID );
            if ( copied != _copyTextHashMap.end() && copied->second == textHash )
                continue;
            EditorDocumentAutosaveEntry entry{};
            entry._documentPath = std::move( fileID );
            entry._text         = std::move( *text );
            entry._textHash     = textHash;
            inoutEntries.push_back( std::move( entry ) );
            result = DocumentAutosaveResult::Ready;
        }
        return result;
    }

    void EditorStateDocumentPanel::confirmAutosaveCopy( string_view documentPath, uint64 textHash )
    {
        // 깨끗해진 뒤에 온 확정도 받는다 — 워커가 그 뒤에 쓴 사본을 다음 `removeStaleCopies` 가 지운다.
        _copyTextHashMap[string{ documentPath }] = textHash;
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
            if ( filePath.has_value() && prepareFileRestore( *filePath ) )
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

    void EditorStateDocumentPanel::removeStaleCopies( const vector<DiskPath>& paths )
    {
        vector<string> keptIDs;
        for ( const DiskPath& path : paths )
        {
            keptIDs.push_back( EditorDocumentAutosaveEntry::makeFileID( path.str() ) );
        }
        vector<string> staleList;
        for ( const auto& [fileID, textHash] : _copyTextHashMap )
        {
            if ( VectorUtil::contains( keptIDs, fileID ) == false )
                staleList.push_back( fileID );
        }
        for ( const string& fileID : staleList )
        {
            EditorDocumentAutosaveEntry::remove( EditorAutosaveCommands::getSessionFolder(), fileID );
            _copyTextHashMap.erase( fileID );
        }
    }
} // namespace sw::editor
