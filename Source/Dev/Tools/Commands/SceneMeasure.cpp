#include "pch.h"

#include "Dev/Tools/Commands/SceneMeasure.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    SceneMeasure SceneMeasure::between( const float3& from, const float3& to )
    {
        const float3 delta = to - from;
        SceneMeasure result{};
        result._distance           = delta.getLength();
        result._horizontalDistance = MathUtil::sqrt( delta._x * delta._x + delta._z * delta._z );
        result._headingDegrees     = MathUtil::atan2( delta._x, delta._z ) * MathUtil::kRadianToDegree;
        result._pitchDegrees       = MathUtil::atan2( delta._y, result._horizontalDistance ) * MathUtil::kRadianToDegree;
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
} // namespace sw
