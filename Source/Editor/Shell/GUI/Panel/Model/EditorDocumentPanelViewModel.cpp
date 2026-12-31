#include "pch.h"

#include "Editor/Shell/GUI/Panel/Model/EditorDocumentPanelViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveSubsystem.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"

namespace sw::editor
{
    unique_ptr<EditorDocument> EditorDocumentPanelViewModel::makeDocument()
    {
        return make_unique<EditorDocument>( EditorUndoHistorySubsystem::makeConfiguredLimit( editor::EditorSubsystem::getSubsystem<EditorToolDefaults>() ) );
    }

    string_view EditorDocumentPanelViewModel::getFocusedPath()
    {
        const EditorAssetPathSubsystem* const pAssetPath = editor::EditorSubsystem::findSubsystem<EditorAssetPathSubsystem>(); // 셸 없는 패널 테스트는 포커스도 없다
        return pAssetPath != nullptr ? string_view{ pAssetPath->getFocusedAssetPath() } : string_view{};
    }

    void EditorDocumentPanelViewModel::setFocusedPath( string_view assetPath )
    {
        editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().setFocusedAssetPath( string{ assetPath }.c_str() );
    }

    bool EditorDocumentPanelViewModel::tryCollectOpenCandidates( const EditorAssetType& type, const Delegate<bool( string_view )>& accept, vector<string>& outListPath )
    {
        vector<EditorAssetIndexEntry> listEntry;
        const bool                    bIndexed = EditorAssetClassifier::tryCollectIndexedEntries( editor::EditorSubsystem::getSubsystem<AssetPaths>(), listEntry );
        filterCandidates( listEntry, type, accept, outListPath );
        return bIndexed;
    }

    void EditorDocumentPanelViewModel::filterCandidates( const vector<EditorAssetIndexEntry>& listEntry, const EditorAssetType& type, const Delegate<bool( string_view )>& accept, vector<string>& outListPath )
    {
        outListPath.clear();
        for ( const EditorAssetIndexEntry& entry : listEntry )
        {
            if ( entry._type == type && accept( string_view{ entry._path } ) )
                outListPath.push_back( entry._path );
        }
        VectorUtil::sortUnique( outListPath );
    }

    string EditorDocumentPanelViewModel::makeFileID( const DiskPath& absolutePath )
    {
        return EditorDocumentAutosaveEntry::makeFileID( absolutePath.str() );
    }

    void EditorDocumentPanelViewModel::removeCopy( string_view copyID )
    {
        const EditorAutosaveSubsystem* const pAutosave = editor::EditorSubsystem::findSubsystem<EditorAutosaveSubsystem>(); // 셸 없는 패널 테스트는 사본도 없다
        if ( pAutosave != nullptr )
            EditorDocumentAutosaveEntry::remove( pAutosave->getSessionFolder(), copyID );
    }

    void EditorDocumentPanelViewModel::removeStaleCopies( EditorDocument& document, const vector<EditorDocumentFileText>& listFile )
    {
        vector<string> listKeptID;
        for ( const EditorDocumentFileText& file : listFile )
        {
            listKeptID.push_back( file._copyID );
        }
        for ( const string& copyID : document.takeStaleCopies( listKeptID ) )
        {
            removeCopy( copyID );
        }
    }

    bool EditorDocumentPanelViewModel::takeCopies( EditorDocument& document, vector<EditorDocumentFileText> listFile, vector<EditorDocumentAutosaveEntry>& inoutListEntry )
    {
        removeStaleCopies( document, listFile );
        const size_t firstIndex = inoutListEntry.size();
        for ( EditorDocumentFileText& file : listFile )
        {
            if ( file._text.has_value() == false )
                continue;
            const uint64 textHash = ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( file._text->data() ), file._text->size() } );
            if ( document.isCopyWritten( file._copyID, textHash ) )
                continue;
            EditorDocumentAutosaveEntry entry{};
            entry._documentPath = std::move( file._copyID );
            entry._text         = std::move( *file._text );
            entry._textHash     = textHash;
            inoutListEntry.push_back( std::move( entry ) );
        }
        return inoutListEntry.size() > firstIndex;
    }

    bool EditorDocumentPanelViewModel::takeRestoreText( string_view assetPath, string& outText )
    {
        EditorAutosaveSubsystem* const pAutosave = editor::EditorSubsystem::findSubsystem<EditorAutosaveSubsystem>(); // 셸 없는 패널 테스트는 복원 청도 없다
        return pAutosave != nullptr && pAutosave->takePendingDocumentRestore( assetPath, outText );
    }

    bool EditorDocumentPanelViewModel::applyPendingFileRestore( const utf8* pPanelTitle, const FilePredicate& owns, const FileTextHandler& apply )
    {
        EditorAutosaveSubsystem* const pAutosave = editor::EditorSubsystem::findSubsystem<EditorAutosaveSubsystem>(); // 셸 없는 패널 테스트는 복원 청도 없다
        string_view                    documentPath;
        string_view                    text;
        if ( pAutosave == nullptr || pAutosave->peekPendingDocumentRestore( documentPath, text ) == false )
            return false;
        const optional<AbsolutePath> filePath = EditorDocumentAutosaveEntry::resolveFileID( documentPath );
        if ( filePath.has_value() == false || owns( *filePath ) == false )
            return false;
        const string fileID{ documentPath }; // 청을 거두면 두 글이 사라진다
        if ( apply( *filePath, string{ text } ) == false )
        {
            pAutosave->cancelPendingDocumentRestore();
            SW_LOG_WARNING_ID( "EditorStateDocumentPanel.CopyNotApplied", "Autosave: the copy of %# could not be applied to %#", fileID, pPanelTitle );
            return false;
        }
        string takenText;
        (void)pAutosave->takePendingDocumentRestore( fileID, takenText ); // 방금 본 청이다 — 사본과 후보를 지운다
        return true;
    }
} // namespace sw::editor
