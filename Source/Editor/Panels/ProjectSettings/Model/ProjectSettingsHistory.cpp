#include "pch.h"

#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsHistory.h"

#include "Editor/Common/Workspace/Undo/EditorStateTextHistory.h"
#include "Editor/Panels/ProjectSettings/Model/ProjectSettingsPage.h"

namespace sw::editor
{
    namespace
    {
        struct ProjectSettingsHistoryInternal
        {
            static void finishMove( ProjectSettingsPage& page, const ProjectSettingsMovedDelegate& onMoved )
            {
                page.refreshDirty();
                if ( onMoved.isBound() )
                    onMoved( page );
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    ProjectSettingsHistory::ProjectSettingsHistory( CommandStack& stack )
        : _pHistory{ make_unique<EditorStateTextHistory>( stack ) }
    {
    }

    ProjectSettingsHistory::~ProjectSettingsHistory() = default;

    void ProjectSettingsHistory::selectPage( ProjectSettingsPage& page, const ProjectSettingsMovedDelegate& onMoved )
    {
        ProjectSettingsPage* const pPage = &page;
        EditorStateTextSource      source;
        if ( page._entry.isTable() == false && page._document.isOpen() )
        {
            source._capture = SW_DELEGATE_LAMBDA( Delegate<string()>, [pPage]()
            { return pPage->_document.captureText(); } );
            source._restore = SW_DELEGATE_LAMBDA( Delegate<void( string_view )>, [pPage, onMoved]( string_view text )
            {
                if ( pPage->_document.applyText( text ) )
                    ProjectSettingsHistoryInternal::finishMove( *pPage, onMoved );
            } );
        }
        _pHistory->selectSource( source );
    }

    void ProjectSettingsHistory::notifyEdited( string_view label, EditInteraction interaction )
    {
        _pHistory->notifyEdited( label, interaction );
    }

    void ProjectSettingsHistory::flush( EditInteraction interaction )
    {
        _pHistory->flush( interaction );
    }

    void ProjectSettingsHistory::clear()
    {
        _pHistory->clear();
    }
} // namespace sw::editor
