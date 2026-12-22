#include "pch.h"

#include "Game/Framework/Runtime/Character/Navigation/NavGridObstacle.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"

namespace sw
{
    uint32 NavGridObstacle::blockBody( NavGrid& inoutGrid, const WorldOrigin& worldOrigin, const RigidBodyComponent& body, float32 clearance )
    {
        float3     position{};
        quaternion rotation{};
        float3     scale{};
        if ( PhysicsComponent::readWorldPose( body, position, rotation, scale ) == false )
            return 0; // 배율 0 — 물리도 짓지 않는 바디다
        NavMeshGeometry geometry;
        geometry.setWorldOrigin( worldOrigin );
        const float4x4 world = float4x4::makeTrs( position, rotation, float3{ 1.0f, 1.0f, 1.0f } );
        for ( const PhysicsShapeDesc3D& shape : body.getShapes() )
        {
            if ( geometry.addPhysicsShape( PhysicsComponent::makeScaledShape( shape, scale ), world, 0 ) == false )
                NavMeshGeometry::reportLeftOut( body.getOwnerName().view(), "nav grid blocker shape" );
        }
        if ( geometry.isEmpty() )
            return 0;
        const float3 margin{ clearance, 0.0f, clearance };
        const float3 minimum = geometry.getBounds()._min - margin;
        const float3 maximum = geometry.getBounds()._max + margin;
        // 격자 안으로 자른 범위만 돈다 — 격자보다 훨씬 큰 바디(지형 판)는 격자 밖 칸을 수억 번 돌았다.
        const int2 minimumCell = inoutGrid.computeCell( minimum );
        const int2 maximumCell = inoutGrid.computeCell( maximum );
        const int2 first{ MathUtil::max( minimumCell._x, 0 ), MathUtil::max( minimumCell._y, 0 ) };
        const int2 last{ MathUtil::min( maximumCell._x, inoutGrid.getWidth() - 1 ), MathUtil::min( maximumCell._y, inoutGrid.getHeight() - 1 ) };
        uint32     count = 0;
        for ( int32 cellY = first._y; cellY <= last._y; ++cellY )
        {
            for ( int32 cellX = first._x; cellX <= last._x; ++cellX )
            {
                const float3 center  = inoutGrid.computeCellCenter( int2{ cellX, cellY } );
                const bool   bInside = minimum._x <= center._x && center._x <= maximum._x && minimum._z <= center._z && center._z <= maximum._z;
                if ( bInside == false )
                    continue;
                inoutGrid.setBlocked( cellX, cellY, true );
                ++count;
            }
        }
        return count;
    }
} // namespace sw
