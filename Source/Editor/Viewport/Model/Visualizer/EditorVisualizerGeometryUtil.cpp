#include "pch.h"

#include "Editor/Viewport/Model/Visualizer/EditorVisualizerGeometryUtil.h"

#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/OrientationUtil.h"

#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/World/Physics/Component/BoxCollider2DComponent.h"

namespace sw::editor
{
    void EditorVisualizerGeometryUtil::computeColliderCorners( const BoxCollider2DComponent& collider, float3 ( &outArrCorner )[4] )
    {
        const BoxCollider2DComponent::Shape shape  = collider.getWorldShape();
        const float2                        sideX  = shape._axisX * MathUtil::max( shape._halfExtents._x, kMinColliderHalfExtent );
        const float2                        sideY  = shape._axisY * MathUtil::max( shape._halfExtents._y, kMinColliderHalfExtent );
        const float32                       worldZ = collider.getWorldPosition()._z;
        const auto                          corner = [&]( float32 signX, float32 signY )
        {
            const float2 point = shape._center + sideX * signX + sideY * signY;
            return float3{ point._x, point._y, worldZ };
        };
        outArrCorner[0] = corner( -1.0f, -1.0f );
        outArrCorner[1] = corner( 1.0f, -1.0f );
        outArrCorner[2] = corner( 1.0f, 1.0f );
        outArrCorner[3] = corner( -1.0f, 1.0f );
    }

    void EditorVisualizerGeometryUtil::appendArc( vector<EditorVisualizerLine>& outListLine, const float3& center, float32 radius, float32 startYaw, float32 sweep,
                                                  uint32 segmentCount, const EditorVisualizerLine& prototype )
    {
        if ( radius <= 0.0f || segmentCount == 0 )
            return;
        const auto pointAt = [&]( uint32 step )
        {
            const float32 yaw = startYaw + sweep * static_cast<float32>( step ) / static_cast<float32>( segmentCount );
            return center + OrientationUtil::computeForward( yaw ) * radius;
        };
        for ( uint32 step = 0; step < segmentCount; ++step )
        {
            EditorVisualizerLine line = prototype;
            line._from                = pointAt( step );
            line._to                  = pointAt( step + 1 );
            outListLine.push_back( line );
        }
    }

    void EditorVisualizerGeometryUtil::appendAxes( vector<EditorVisualizerLine>& outListLine, const float3& origin, const quaternion& rotation, float32 length,
                                                   const EditorVisualizerLine& prototype )
    {
        static constexpr EditorVisualizerColorRole kArrAxisRole[] = { EditorVisualizerColorRole::AxisX, EditorVisualizerColorRole::AxisY, EditorVisualizerColorRole::AxisZ };
        const float3                               arrAxis[]      = { float3::UnitX, float3::UnitY, float3::UnitZ };
        for ( uint32 axis = 0; axis < 3; ++axis )
        {
            EditorVisualizerLine line = prototype;
            line._from                = origin;
            line._to                  = origin + float3::transform( arrAxis[axis], rotation ) * length;
            line._colorRole           = kArrAxisRole[axis];
            outListLine.push_back( line );
        }
    }

    void EditorVisualizerGeometryUtil::appendCross( vector<EditorVisualizerLine>& outListLine, const float3& center, float32 arm, const EditorVisualizerLine& prototype )
    {
        const float3 arrAxis[] = { float3::UnitX, float3::UnitY, float3::UnitZ };
        for ( const float3& axis : arrAxis )
        {
            EditorVisualizerLine line = prototype;
            line._from                = center - axis * arm;
            line._to                  = center + axis * arm;
            outListLine.push_back( line );
        }
    }
} // namespace sw::editor
