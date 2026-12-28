#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Weapon/Ballistics.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/PhysicsSubsystem.h"

namespace sw
{
    bool Ballistics::tryComputeLaunchDirection( const float3& from, const float3& to, float32 speed, float32 gravityScale, bool bHighArc, float3& outDirection )
    {
        const float3  delta      = to - from;
        const float32 horizontal = delta.getHorizontal().getLength();
        const float32 gravity    = PhysicsSubsystem::getConfiguredGravityMagnitude() * gravityScale;
        if ( speed <= 0.0f )
            return false;
        if ( gravity <= MathUtil::kEpsilon || horizontal < MathUtil::kEpsilon )
        {
            const float32 length   = delta.getLength();
            const bool    bTooHigh = gravity > MathUtil::kEpsilon && delta._y > 0.0f && speed * speed < 2.0f * gravity * delta._y;
            if ( length < MathUtil::kEpsilon || bTooHigh )
                return false;
            outDirection = delta * ( 1.0f / length );
            return true;
        }
        // tan θ = (v² ± √(v⁴ − g(g x² + 2 y v²))) / (g x)
        const float32 speedSquared = speed * speed;
        const float32 discriminant = speedSquared * speedSquared - gravity * ( gravity * horizontal * horizontal + 2.0f * delta._y * speedSquared );
        if ( discriminant < 0.0f )
            return false;
        const float32 root     = MathUtil::sqrt( discriminant );
        const float32 tanTheta = ( speedSquared + ( bHighArc ? root : -root ) ) / ( gravity * horizontal );
        const float32 cosTheta = 1.0f / MathUtil::sqrt( 1.0f + tanTheta * tanTheta );
        const float32 sinTheta = tanTheta * cosTheta;
        outDirection           = float3{ delta._x / horizontal * cosTheta, sinTheta, delta._z / horizontal * cosTheta };
        return true;
    }

    bool Ballistics::tryComputeInterceptPoint( const float3& shooter, const float3& target, const float3& targetVelocity, float32 speed, float3& outPoint )
    {
        const float3  offset = target - shooter;
        const float32 a      = targetVelocity.getLengthSquared() - speed * speed;
        const float32 b      = 2.0f * ( offset._x * targetVelocity._x + offset._y * targetVelocity._y + offset._z * targetVelocity._z );
        const float32 c      = offset.getLengthSquared();
        float32       time   = -1.0f;
        if ( MathUtil::abs( a ) < MathUtil::kEpsilon )
        {
            if ( MathUtil::abs( b ) > MathUtil::kEpsilon )
                time = -c / b;
        }
        else
        {
            const float32 discriminant = MathUtil::computeDiscriminant( a, b, c );
            if ( discriminant >= 0.0f )
            {
                const float32 root  = MathUtil::sqrt( discriminant );
                const float32 timeA = ( -b - root ) / ( 2.0f * a );
                const float32 timeB = ( -b + root ) / ( 2.0f * a );
                const float32 low   = MathUtil::min( timeA, timeB );
                const float32 high  = MathUtil::max( timeA, timeB );
                time                = low > 0.0f ? low : high;
            }
        }
        if ( time <= 0.0f )
            return false;
        outPoint = target + targetVelocity * time;
        return true;
    }

    float32 Ballistics::computeDrop( float32 distance, float32 speed, float32 gravityScale )
    {
        if ( speed <= 0.0f )
            return 0.0f;
        const float32 time = distance / speed;
        return 0.5f * PhysicsSubsystem::getConfiguredGravityMagnitude() * gravityScale * time * time;
    }
} // namespace sw
