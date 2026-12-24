#include "pch.h"

#include "Engine/World/Environment/EnvironmentUtil.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    bool EnvironmentUtil::findViewPosition( const GameObjectManager& manager, float3& outPosition )
    {
        float3 forward{};
        return findView( manager, outPosition, forward );
    }

    bool EnvironmentUtil::findView( const GameObjectManager& manager, float3& outPosition, float3& outForward )
    {
        return manager.tryGetViewPose( outPosition, outForward );
    }
} // namespace sw
