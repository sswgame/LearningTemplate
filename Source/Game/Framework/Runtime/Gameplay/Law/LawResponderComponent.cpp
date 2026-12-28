#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawResponderComponent.h"

#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    LawResponderComponent::LawResponderComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void LawResponderComponent::advance( const optional<float3>& incident, float32 seconds )
    {
        SceneComponent*          pScene   = getOwner().getPrimarySceneComponent();
        const GameObjectManager* pManager = findManager();
        const bool               bPlaced  = pScene != nullptr && pManager != nullptr;
        if ( bPlaced == false )
            return;
        const WorldOrigin& origin   = pManager->getWorldOrigin();
        const float3       position = pScene->getWorldPosition();
        if ( _bHomeTaken == SW_FALSE )
        {
            _home       = origin.toAbsolute( position );
            _bHomeTaken = SW_TRUE;
        }
        const float3 home        = origin.toLocal( _home );
        const bool   bResponding = incident.has_value() && float3::getDistance( home, *incident ) <= _jurisdiction;
        const float3 goal        = bResponding ? *incident : home;
        _bResponding             = bResponding ? SW_TRUE : SW_FALSE;
        const float3 next        = computeStep( position, goal, _speed * seconds, bResponding ? _standOff : 0.0f );
        if ( next._x == position._x && next._z == position._z )
            return;
        // 걷는 쪽을 본다 — 목격 판정(`LawWitnessComponent`)의 시야가 +Z 앞이다.
        pScene->setLocalRotation( float3{ 0.0f, OrientationUtil::computeYaw( next - position ), 0.0f } );
        pScene->setWorldPosition( next );
    }

    float3 LawResponderComponent::computeStep( const float3& from, const float3& goal, float32 maxDistance, float32 standOff )
    {
        const float32 deltaX   = goal._x - from._x;
        const float32 deltaZ   = goal._z - from._z;
        const float32 distance = float3::getHorizontalDistance( from, goal );
        if ( distance <= standOff )
            return from;
        const float32 ratio = MathUtil::min( maxDistance, distance - standOff ) / distance;
        return float3{ from._x + deltaX * ratio, from._y, from._z + deltaZ * ratio };
    }
} // namespace sw
