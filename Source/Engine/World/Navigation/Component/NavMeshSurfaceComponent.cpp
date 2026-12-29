#include "pch.h"

#include "Engine/World/Navigation/Component/NavMeshSurfaceComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    void NavMeshSurfaceComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _navRegistration = manager.getSubsystem<SceneNavigationSubsystem>().registerSurface( this );
    }

    void NavMeshSurfaceComponent::onUnregister( GameObjectManager& manager )
    {
        _navRegistration.reset();
        Component::onUnregister( manager );
    }

    bool NavMeshSurfaceComponent::supportsAgentType( const hashed_string& agentType, const hashed_string& defaultAgentType ) const
    {
        if ( _listAgentType.empty() )
            return agentType.empty() || agentType == defaultAgentType;
        return ContainerUtil::containsIf( _listAgentType, [&]( const hashed_string& covered )
        { return covered == agentType || ( agentType.empty() && covered == defaultAgentType ); } );
    }
} // namespace sw
