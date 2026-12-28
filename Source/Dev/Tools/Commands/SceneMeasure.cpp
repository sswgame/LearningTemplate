#include "pch.h"

#include "Dev/Tools/Commands/SceneMeasure.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

namespace sw
{
    SceneMeasure SceneMeasure::between( const float3& from, const float3& to )
    {
        const float3 delta = to - from;
        SceneMeasure result{};
        result._distance           = delta.getLength();
        result._horizontalDistance = float3::getHorizontalDistance( from, to );
        result._headingDegrees     = OrientationUtil::computeYaw( delta ) * MathUtil::kRadianToDegree;
        result._pitchDegrees       = OrientationUtil::computePitch( delta ) * MathUtil::kRadianToDegree;
        return result;
    }

    float32 SceneMeasure::computeViewAngleDegrees( const float3& eye, const float3& forward, const float3& point )
    {
        const float3  toPoint = point - eye;
        const float32 length  = toPoint.getLength() * forward.getLength();
        if ( length <= MathUtil::kEpsilon )
            return kOppositeDegrees;
        return MathUtil::acos( toPoint.dot( forward ) / length ) * MathUtil::kRadianToDegree;
    }

    float3 SceneMeasure::computeFreeMove( const float3& forward, const float3& axis, float32 distance )
    {
        // cross(위, 앞) — +Z 를 보면 +X 가 오른쪽이다
        float3        right{ forward._z, 0.0f, -forward._x };
        const float32 length = right.getLength();
        if ( length > MathUtil::kEpsilon )
            right = right * ( 1.0f / length );
        return ( right * axis._x + float3( 0.0f, axis._y, 0.0f ) + forward * axis._z ) * distance;
    }
} // namespace sw
