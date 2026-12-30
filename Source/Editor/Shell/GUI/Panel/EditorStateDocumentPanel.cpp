#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorStateDocumentPanel.h"

#include "Core/Log/Logger.h"

#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Shell/GUI/Panel/Model/EditorDocumentPanelViewModel.h"

namespace sw::editor
{
    EditorStateDocumentPanel::EditorStateDocumentPanel( EditorTextExtent initialSize )
        : EditorDocumentPanelBase{ OwnerKey<EditorStateDocumentPanel>{}, initialSize }
    {
    }

    EditSnapshotHistory<string, string>& EditorStateDocumentPanel::getStateHistory()
    {
        return getEditorDocument().getTextHistory();
    }

    void EditorStateDocumentPanel::collectFileTexts( vector<EditorDocumentFileText>& outListFile ) const
    {
        vector<DiskPath> listPath;
        collectFilesToSave( listPath );
        for ( const DiskPath& path : listPath )
        {
            EditorDocumentFileText file{ EditorDocumentPanelViewModel::makeFileID( path ), nullopt };
            expected<string>       text = makeFileText( path );
            if ( text.has_value() )
                file._text = std::move( *text );
            else
                SW_LOG_WARNING_ID( "EditorStateDocumentPanel.CopyTextFailed", "Autosave: %# has no copy of %# - %#", getPanelTitle(), path.str(), text.error() );
            outListFile.push_back( std::move( file ) );
        }
    }

    void EditorStateDocumentPanel::flushDocumentInteraction()
    {
        EditorDocumentPanelBase::flushDocumentInteraction();
        const bool bRestored = EditorDocumentPanelViewModel::applyPendingFileRestore( getPanelTitle(), SW_DELEGATE_LAMBDA( EditorDocumentPanelViewModel::FilePredicate, [this]( const DiskPath& path )
        { return prepareFileRestore( path ); } ),
                                                                                      SW_DELEGATE_LAMBDA( EditorDocumentPanelViewModel::FileTextHandler, [this]( const DiskPath& path, const string& text )
        { return applyFileText( path, text ); } ) );
        if ( bRestored )
            markDocumentDirty();
    }
} // namespace sw::editor
