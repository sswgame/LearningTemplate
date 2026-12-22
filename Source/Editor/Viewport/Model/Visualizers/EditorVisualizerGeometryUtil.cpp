#include "pch.h"

#include "Editor/Viewport/Model/Visualizers/EditorVisualizerGeometryUtil.h"

#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/World/Physics/Component/BoxCollider2DComponent.h"

namespace sw::editor
{
    void EditorVisualizerGeometryUtil::computeColliderCorners( const BoxCollider2DComponent& collider, float3 ( &outArrCorner )[4] )
    {
        const BoxCollider2DShape shape  = collider.getWorldShape();
        const float2             sideX  = shape._axisX * MathUtil::max( shape._halfExtents._x, kMinColliderHalfExtent );
        const float2             sideY  = shape._axisY * MathUtil::max( shape._halfExtents._y, kMinColliderHalfExtent );
        const float32            worldZ = collider.getWorldPosition()._z;
        const auto               corner = [&]( float32 signX, float32 signY )
        {
            const float2 point = shape._center + sideX * signX + sideY * signY;
            return float3{ point._x, point._y, worldZ };
        };
        outArrCorner[0] = corner( -1.0f, -1.0f );
        outArrCorner[1] = corner( 1.0f, -1.0f );
        outArrCorner[2] = corner( 1.0f, 1.0f );
        outArrCorner[3] = corner( -1.0f, 1.0f );
    }
} // namespace sw::editor
