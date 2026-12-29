/**
 * @file ModifierGizmoMath.cpp
 * @brief 모디파이어 뷰포트 편집의 순수 계산(레이 거리 · 교점 · 끌기 이동량 · 범위 사각형)을 구현합니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/ModifierGizmoMath.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 레이(반직선)와 점 사이의 거리입니다. 점이 레이 뒤에 있으면 원점까지의 거리입니다. */
        float32 computeRayPointDistance( const float3& rayOrigin, const float3& rayDirection, const float3& point )
        {
            const float32 along = MathUtil::max( ( point - rayOrigin ).dot( rayDirection ), 0.0f );
            return ( rayOrigin + rayDirection * along - point ).getLength();
        }
    } // namespace

    float32 ModifierGizmoMath::computeClosestLineParameter( const float3& rayOrigin, const float3& rayDirection, const float3& lineOrigin, const float3& lineDirection )
    {
        // 두 직선의 최근접점(Sunday): w0 = 레이 원점 - 직선 원점
        const float3  offset      = rayOrigin - lineOrigin;
        const float32 rayDot      = rayDirection.dot( rayDirection );
        const float32 crossDot    = rayDirection.dot( lineDirection );
        const float32 lineDot     = lineDirection.dot( lineDirection );
        const float32 rayOffset   = rayDirection.dot( offset );
        const float32 lineOffset  = lineDirection.dot( offset );
        const float32 denominator = rayDot * lineDot - crossDot * crossDot;
        if ( MathUtil::abs( denominator ) <= MathUtil::kEpsilon * MathUtil::max( rayDot * lineDot, 1.0f ) )
            return 0.0f;
        return ( rayDot * lineOffset - crossDot * rayOffset ) / denominator;
    }

    float32 ModifierGizmoMath::computeRaySegmentDistance( const float3& rayOrigin, const float3& rayDirection, const float3& segmentA, const float3& segmentB )
    {
        const float3  segment = segmentB - segmentA;
        const float32 length2 = segment.dot( segment );
        if ( length2 <= MathUtil::kEpsilonSquared )
            return computeRayPointDistance( rayOrigin, rayDirection, segmentA );
        // 직선 최근접 매개변수를 선분으로 자른 점과, 두 끝점 중 가장 가까운 것을 본다(레이 뒤쪽 자르기까지 함께 덮는다)
        const float32 parameter = MathUtil::saturate( computeClosestLineParameter( rayOrigin, rayDirection, segmentA, segment ) );
        const float32 middle    = computeRayPointDistance( rayOrigin, rayDirection, segmentA + segment * parameter );
        const float32 endA      = computeRayPointDistance( rayOrigin, rayDirection, segmentA );
        const float32 endB      = computeRayPointDistance( rayOrigin, rayDirection, segmentB );
        return MathUtil::min( middle, MathUtil::min( endA, endB ) );
    }

    bool ModifierGizmoMath::tryIntersectRayPlane( const float3& rayOrigin, const float3& rayDirection, const float3& planePoint, const float3& planeNormal,
                                                  float3& outPoint )
    {
        const Ray ray{ rayOrigin, rayDirection };
        float32   distance = 0.0f;
        if ( Ray::intersectPlane( ray, planePoint, planeNormal, MathUtil::kMaxFloat, distance ) == false )
            return false;
        outPoint = ray.getPoint( distance );
        return true;
    }

    bool ModifierGizmoMath::tryComputePlaneDragDelta( const float3& startRayOrigin, const float3& startRayDirection, const float3& rayOrigin,
                                                      const float3& rayDirection, const float3& planePoint, const float3& planeNormal, float3& outDelta )
    {
        float3 startPoint{ 0.0f, 0.0f, 0.0f };
        float3 nowPoint{ 0.0f, 0.0f, 0.0f };
        if ( tryIntersectRayPlane( startRayOrigin, startRayDirection, planePoint, planeNormal, startPoint ) == false ||
             tryIntersectRayPlane( rayOrigin, rayDirection, planePoint, planeNormal, nowPoint ) == false )
            return false;
        outDelta = nowPoint - startPoint;
        return true;
    }

    optional<int32> ModifierGizmoMath::findPointOnRay( const float3& rayOrigin, const float3& rayDirection, const vector<float3>& listPoint, float32 radius )
    {
        optional<int32> found;
        float32         bestAlong = 0.0f;
        for ( size_t index = 0; index < listPoint.size(); ++index )
        {
            const float32 along = ( listPoint[index] - rayOrigin ).dot( rayDirection );
            if ( along < 0.0f || computeRayPointDistance( rayOrigin, rayDirection, listPoint[index] ) > radius )
                continue;
            if ( found.has_value() == false || along < bestAlong )
            {
                found     = static_cast<int32>( index );
                bestAlong = along;
            }
        }
        return found;
    }

    float32 ModifierGizmoMath::computeSignedAngleDegree( const float3& from, const float3& to, const float3& axis )
    {
        const float32 axisLength = axis.getLength();
        if ( axisLength <= MathUtil::kEpsilon )
            return 0.0f;
        const float3 unitAxis      = axis / axisLength;
        const float3 fromProjected = from - unitAxis * from.dot( unitAxis );
        const float3 toProjected   = to - unitAxis * to.dot( unitAxis );
        if ( fromProjected.getLengthSquared() <= MathUtil::kEpsilonSquared || toProjected.getLengthSquared() <= MathUtil::kEpsilonSquared )
            return 0.0f;
        const float32 sine   = unitAxis.dot( fromProjected.cross( toProjected ) );
        const float32 cosine = fromProjected.dot( toProjected );
        return MathUtil::toDegree( MathUtil::atan2( sine, cosine ) );
    }

    bool ModifierGizmoMath::tryMakeLimitQuad( const AABB& bounds, uint32 axisIndex, float32 fraction, vector<float3>& outListCorner )
    {
        outListCorner.clear();
        if ( bounds.isValid() == false )
            return false;
        const uint32  axis       = MathUtil::min( axisIndex, 2u );
        const uint32  axisU      = ( axis + 1 ) % 3;
        const uint32  axisV      = ( axis + 2 ) % 3;
        const float32 coordinate = MeshModifier::getComponent( bounds._min, axis ) + fraction * MeshModifier::getComponent( bounds.getSize(), axis );
        const float32 arrU[]     = { MeshModifier::getComponent( bounds._min, axisU ), MeshModifier::getComponent( bounds._max, axisU ),
                                     MeshModifier::getComponent( bounds._max, axisU ), MeshModifier::getComponent( bounds._min, axisU ) };
        const float32 arrV[]     = { MeshModifier::getComponent( bounds._min, axisV ), MeshModifier::getComponent( bounds._min, axisV ),
                                     MeshModifier::getComponent( bounds._max, axisV ), MeshModifier::getComponent( bounds._max, axisV ) };
        for ( uint32 corner = 0; corner < 4; ++corner )
        {
            float3 point{ 0.0f, 0.0f, 0.0f };
            MeshModifier::setComponent( point, axis, coordinate );
            MeshModifier::setComponent( point, axisU, arrU[corner] );
            MeshModifier::setComponent( point, axisV, arrV[corner] );
            outListCorner.push_back( point );
        }
        return true;
    }

    float3 ModifierGizmoMath::computeDirectionVector( uint32 axisIndex, float32 angleDegree )
    {
        const uint32  axis   = MathUtil::min( axisIndex, 2u );
        const float32 radian = MathUtil::toRadian( angleDegree );
        float3        direction{ 0.0f, 0.0f, 0.0f };
        MeshModifier::setComponent( direction, ( axis + 1 ) % 3, MathUtil::cos( radian ) );
        MeshModifier::setComponent( direction, ( axis + 2 ) % 3, MathUtil::sin( radian ) );
        return direction;
    }

    optional<int32> ModifierGizmoMath::findMirrorIndex( int32 index, int32 countX, int32 countY, int32 countZ, uint32 axisIndex )
    {
        const bool bInvalidMirrorIndex = countX <= 0 || countY <= 0 || countZ <= 0 || index < 0 || index >= countX * countY * countZ || axisIndex > 2;
        if ( bInvalidMirrorIndex )
            return nullopt;
        const int32 indexX  = index % countX;
        const int32 indexY  = ( index / countX ) % countY;
        const int32 indexZ  = index / ( countX * countY );
        const int32 mirrorX = axisIndex == 0 ? countX - 1 - indexX : indexX;
        const int32 mirrorY = axisIndex == 1 ? countY - 1 - indexY : indexY;
        const int32 mirrorZ = axisIndex == 2 ? countZ - 1 - indexZ : indexZ;
        return mirrorX + countX * ( mirrorY + countY * mirrorZ );
    }

    float3 ModifierGizmoMath::applyRotationDelta( const float3& eulerDegree, uint32 axisIndex, float32 deltaDegree )
    {
        // 지금 회전 행렬의 열(모디파이어 단위 축의 기준 공간 방향)을 기즈모 정의 그대로 구한다
        MeshModifier::Gizmo gizmo{};
        gizmo._rotationDegree = eulerDegree;
        float3 arrColumn[3]   = { gizmo.toBaseDirection( float3{ 1.0f, 0.0f, 0.0f } ), gizmo.toBaseDirection( float3{ 0.0f, 1.0f, 0.0f } ),
                                  gizmo.toBaseDirection( float3{ 0.0f, 0.0f, 1.0f } ) };
        // 기준 축 둘레 회전(로드리게스)을 각 열에 건다: 새 회전 = 축 회전 · 지금 회전
        float3 axis{ 0.0f, 0.0f, 0.0f };
        MeshModifier::setComponent( axis, MathUtil::min( axisIndex, 2u ), 1.0f );
        const float32 radian   = MathUtil::toRadian( deltaDegree );
        const float32 cosValue = MathUtil::cos( radian );
        const float32 sinValue = MathUtil::sin( radian );
        for ( float3& column : arrColumn )
        {
            column = column * cosValue + axis.cross( column ) * sinValue + axis * ( axis.dot( column ) * ( 1.0f - cosValue ) );
        }
        // R = Rz · Ry · Rx 풀기: 원소 r(행, 열) = arrColumn[열] 의 행 성분
        const float32 r00    = arrColumn[0]._x;
        const float32 r10    = arrColumn[0]._y;
        const float32 r20    = arrColumn[0]._z;
        const float32 r01    = arrColumn[1]._x;
        const float32 r11    = arrColumn[1]._y;
        const float32 r21    = arrColumn[1]._z;
        const float32 r22    = arrColumn[2]._z;
        const float32 cosY   = MathUtil::sqrt( r00 * r00 + r10 * r10 );
        const float32 angleY = MathUtil::atan2( -r20, cosY );
        float32       angleX = 0.0f;
        float32       angleZ = 0.0f;
        if ( cosY > MathUtil::kLooseEpsilon )
        {
            angleX = MathUtil::atan2( r21, r22 );
            angleZ = MathUtil::atan2( r10, r00 );
        }
        else
        {
            // 짐벌: X 와 Z 가 한 축을 돈다. X = 0 으로 두면 R = Rz · Ry 라 r01 = -sin z, r11 = cos z
            angleZ = MathUtil::atan2( -r01, r11 );
        }
        return float3{ MathUtil::toDegree( angleX ), MathUtil::toDegree( angleY ), MathUtil::toDegree( angleZ ) };
    }
} // namespace sw::editor
