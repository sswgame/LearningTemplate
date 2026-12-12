#include "pch.h"

#include "Editor/Viewport/Model/EditorAssetPlacement.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Editor/Viewport/Model/EditorPlacementDrag.h"
#include "Editor/Viewport/Model/EditorViewportRayPick.h"

#include "Engine/Physics/Collision/PhysicsCastHit.h"
#include "Engine/Physics/IPhysicsScene.h"

namespace sw::editor
{
    bool EditorAssetPlacement::findSurface( const EditorPlacementQuery& query, const Ray& ray, EditorPlacementHit& outHit )
    {
        outHit                 = EditorPlacementHit{};
        const bool    b2D      = query._viewDimension == ViewDimension::Flat2D;
        const float32 maxReach = query._maxDistance;
        if ( maxReach <= 0.0f )
            return false;

        EditorPlacementHit best{};
        best._distance = MathUtil::kMaxFloat;
        if ( b2D == false )
        {
            // 정적 콜라이더 · 지형 — 실제 면과 법선을 준다
            if ( query._pPhysics != nullptr )
            {
                PhysicsCastHit3D physicsHit{};
                if ( query._pPhysics->raycast( ray._origin, ray._direction, maxReach, PhysicsQueryFilter{}, physicsHit ) )
                {
                    best._position = physicsHit._point;
                    best._normal   = physicsHit._normal;
                    best._distance = physicsHit._distance;
                    best._surface  = EditorPlacementSurface::Collider;
                }
            }
            // 콜라이더 없는 오브젝트(메시 · 스프라이트) — 피킹 경계에 닿은 점. 콜라이더 면보다 가까울 때만 쓴다(앞에 선 메시 위에 놓는다)
            EditorPickResult pickResult{};
            const bool       bPicked = EditorViewportRayPick::pick( query._pManager, ray, ViewDimension::Scene3D, pickResult );
            const bool       bNearer = 0.0f <= pickResult._distance && pickResult._distance < best._distance && pickResult._distance <= maxReach;
            if ( bPicked && bNearer )
            {
                best._position = ray.getPoint( pickResult._distance );
                best._normal   = float3{ 0.0f, 1.0f, 0.0f }; // 경계는 면 법선이 없다 — 고스트는 바닥처럼 눕힌다
                best._distance = pickResult._distance;
                best._surface  = EditorPlacementSurface::Bounds;
            }
        }

        if ( best._surface == EditorPlacementSurface::None )
        {
            const uint32 planeAxis = b2D ? 2u : 1u;
            float3       planePoint{};
            if ( EditorViewportRayPick::rayHitsAxisPlane( ray, planeAxis, planePoint ) == false )
                return false;
            const float32 along = ( planePoint - ray._origin ).dot( ray._direction );
            // 3D 는 카메라 뒤의 교점을 버린다 — 화면에 없는 자리다. 2D 는 직교 카메라라 평면 전체가 화면에 있다.
            if ( b2D == false && along < 0.0f )
                return false;
            if ( MathUtil::abs( along ) > maxReach )
                return false;
            best._position = planePoint;
            best._normal   = b2D ? float3{ 0.0f, 0.0f, 1.0f } : float3{ 0.0f, 1.0f, 0.0f };
            best._distance = MathUtil::abs( along );
            best._surface  = EditorPlacementSurface::GroundPlane;
        }

        best._position = snapToGrid( best._position, query._snapStep, query._viewDimension );
        outHit         = best;
        return true;
    }

    float3 EditorAssetPlacement::snapToGrid( const float3& position, float32 step, ViewDimension dimension )
    {
        if ( step <= 0.0f )
            return position;
        float3 snapped = position;
        snapped._x     = MathUtil::round( position._x / step ) * step;
        if ( dimension == ViewDimension::Flat2D )
            snapped._y = MathUtil::round( position._y / step ) * step;
        else
            snapped._z = MathUtil::round( position._z / step ) * step;
        return snapped;
    }
} // namespace sw::editor
