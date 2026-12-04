#include "pch.h"

#include "Editor/Viewport/Model/Visualizers/EditorVisualizerGeometryUtil.h"

#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"

#include "Engine/Physics/Component/BoxCollider2DComponent.h"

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

    void EditorWorldSegment::appendDebugDraw( const DebugDrawQueueSubsystem& queue, ViewDimension cameraDimension, vector<DebugLine>& listScratchLine,
                                              vector<EditorWorldSegment>& outListSegment )
    {
        // 펼치는 규칙(구는 축마다 대원 하나)은 큐 한 곳에 있다 — 게임 뷰 겹치기(DebugDrawCanvasOverlay)와 같은 선분을 그린다.
        listScratchLine.clear();
        queue.appendVisibleSegments( cameraDimension, listScratchLine );
        for ( const DebugLine& line : listScratchLine )
        {
            outListSegment.push_back( EditorWorldSegment{ line._from, line._to, line._color } );
        }
    }
} // namespace sw::editor
