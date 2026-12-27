#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/SceneViewSubsystem.h"

#include "Editor/Panels/Level/Scene/Model/PropertyShapeViewModel.h"

namespace sw::editor
{
    SceneViewSubsystem::SceneViewSubsystem()
        : _listRequest{}
        , _pPropertyShapeSession{ make_unique<PropertyShapeHandleSession>() }
    {
    }

    SceneViewSubsystem::~SceneViewSubsystem() = default;

    void SceneViewSubsystem::resetToFreshEditor()
    {
        _listRequest.clear();
        _pPropertyShapeSession = make_unique<PropertyShapeHandleSession>();
    }

    bool SceneViewSubsystem::popRequest( SceneViewRequest& outRequest )
    {
        if ( _listRequest.empty() )
            return false;
        outRequest = std::move( _listRequest.front() );
        _listRequest.erase( _listRequest.begin() );
        return true;
    }
} // namespace sw::editor
