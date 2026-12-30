#include "pch.h"

#include "Editor/Base/Workspace/View/EditorViewStateSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

namespace sw::editor
{
    void EditorViewStateSubsystem::resetToFreshEditor()
    {
        _gizmoTool         = GizmoToolState{};
        _arrCameraBookmark = array<CameraBookmark, 9>{};
        _uniqueLockedObjectID.clear();
    }

    bool EditorViewStateSubsystem::isObjectLocked( uint64 objectID ) const
    {
        return ContainerUtil::contains( _uniqueLockedObjectID, objectID );
    }

    void EditorViewStateSubsystem::setObjectLocked( uint64 objectID, bool bLocked )
    {
        if ( bLocked )
            _uniqueLockedObjectID.insert( objectID );
        else
            _uniqueLockedObjectID.erase( objectID );
    }

    void EditorViewStateSubsystem::setCameraBookmark( uint32 slot, const CameraBookmark& bookmark )
    {
        if ( slot < _arrCameraBookmark.size() )
        {
            _arrCameraBookmark[slot]         = bookmark;
            _arrCameraBookmark[slot]._bValid = true;
        }
    }

    const CameraBookmark* EditorViewStateSubsystem::getCameraBookmark( uint32 slot ) const
    {
        if ( slot < _arrCameraBookmark.size() && _arrCameraBookmark[slot]._bValid == true )
            return &_arrCameraBookmark[slot];
        return nullptr;
    }

    SW_EDITOR_SUBSYSTEM( EditorViewStateSubsystem );
} // namespace sw::editor
