#include "pch.h"

#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

namespace sw::editor
{
    void EditorPanelRequestSubsystem::requestOpenPanelByID( string_view panelID )
    {
        _requestQueue.push( EditorPanelOpenRequest{ string{ panelID }, EditorAssetType{} } );
    }

    void EditorPanelRequestSubsystem::requestFloatPanelByID( string_view panelID )
    {
        _requestQueue.push( EditorPanelOpenRequest{ string{ panelID }, EditorAssetType{}, true } );
    }

    void EditorPanelRequestSubsystem::requestOpenDocumentPanel( const EditorAssetType& type )
    {
        _requestQueue.push( EditorPanelOpenRequest{ string{}, type } );
    }

    void EditorPanelRequestSubsystem::requestOpenPanelForDocument( string_view assetPath )
    {
        _requestQueue.push( EditorPanelOpenRequest{ string{}, EditorAssetType{}, SW_FALSE, string{ assetPath } } );
    }

    bool EditorPanelRequestSubsystem::takeOpenPanelRequests( vector<EditorPanelOpenRequest>& outListRequest )
    {
        return _requestQueue.takeAll( outListRequest );
    }

    SW_EDITOR_SUBSYSTEM( EditorPanelRequestSubsystem );
} // namespace sw::editor
