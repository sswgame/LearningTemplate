#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/SceneViewSubsystem.h"

#include "Editor/Panels/Level/Scene/Model/PropertyShapeHandleViewModel.h"

namespace sw::editor
{
    SceneViewSubsystem::SceneViewSubsystem()
        : _requests{}
        , _pPropertyShapeSession{ make_unique<PropertyShapeHandleSession>() }
    {
    }

    SceneViewSubsystem::~SceneViewSubsystem() = default;

    void SceneViewSubsystem::resetToFreshEditor()
    {
        _requests.clear();
        _pPropertyShapeSession = make_unique<PropertyShapeHandleSession>();
    }

    bool SceneViewSubsystem::popRequest( SceneViewRequest& outRequest )
    {
        if ( _requests.empty() )
            return false;
        outRequest = _requests.front();
        _requests.erase( _requests.begin() );
        return true;
    }
} // namespace sw::editor
