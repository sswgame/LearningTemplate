#include "pch.h"

#include "Engine/World/Environment/EnvironmentUtil.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/SceneViewSet.h"

namespace sw
{
    bool EnvironmentUtil::tryGetViewPosition( const GameObjectManager& manager, float3& outPosition )
    {
        float3 forward{};
        return tryGetView( manager, outPosition, forward );
    }

    bool EnvironmentUtil::tryGetView( const GameObjectManager& manager, float3& outPosition, float3& outForward )
    {
        return manager.getViews().tryGetPose( outPosition, outForward );
    }
} // namespace sw
