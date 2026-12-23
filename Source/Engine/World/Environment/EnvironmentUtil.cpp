#include "pch.h"

#include "Engine/World/Environment/EnvironmentUtil.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"

namespace sw
{
    bool EnvironmentUtil::findViewPosition( const GameObjectManager& manager, float3& outPosition )
    {
        float3 forward{};
        return findView( manager, outPosition, forward );
    }

    bool EnvironmentUtil::findView( const GameObjectManager& manager, float3& outPosition, float3& outForward )
    {
        const CameraRegistry& registry = manager.getCameraRegistry();
        // 씬이 이번 프레임에 고른 카메라(시퀀서 컷 · 덮어쓰기 포함)가 먼저다 — 그리는 시점과 다른 곳에서 LOD 를 고르면 컷마다 튄다.
        const CameraComponent* pCamera = manager.getFrameCamera();
        if ( pCamera == nullptr )
            pCamera = registry.selectCamera( CameraRole::Game );
        if ( pCamera == nullptr && registry.getAll().empty() == false )
            pCamera = registry.getAll()[0];
        if ( pCamera == nullptr )
            return false;
        outPosition = pCamera->getCameraPosition();
        outForward  = pCamera->getCameraForward();
        return true;
    }
} // namespace sw
