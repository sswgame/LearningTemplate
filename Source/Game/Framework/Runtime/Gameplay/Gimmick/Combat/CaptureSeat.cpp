#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/CaptureSeat.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    float3 CaptureSeat::samplePath( const vector<float3>& points, float32 cursor )
    {
        const size_t count = points.size();
        if ( count == 0 )
            return float3{};
        const float32 bounded = MathUtil::max( 0.0f, cursor );
        const size_t  segment = static_cast<size_t>( bounded );
        const float32 ratio   = bounded - static_cast<float32>( segment );
        const float3& before  = points[( segment + count - 1 ) % count];
        const float3& from    = points[segment % count];
        const float3& to      = points[( segment + 1 ) % count];
        const float3& after   = points[( segment + 2 ) % count];
        return float3::catmullRom( before, from, to, after, ratio );
    }

    void CaptureSeat::seatAt( const vector<float3>& points, const float3& center, const float3& position )
    {
        float32 bestDistance = MathUtil::kMaxFloat;
        for ( size_t index = 0; index < points.size(); ++index )
        {
            const float32 distance = float3::getDistanceSquared( center + points[index], position );
            if ( distance < bestDistance )
            {
                bestDistance = distance;
                _pathCursor  = static_cast<float32>( index );
            }
        }
        _position    = position;
        _entryOffset = points.empty() ? float3{} : position - ( center + samplePath( points, _pathCursor ) );
    }

    void CaptureSeat::advance( const vector<float3>& points, const float3& center, float32 speed, float32 deltaTime )
    {
        const size_t count = points.size();
        _age += deltaTime;
        if ( count == 0 || deltaTime <= 0.0f )
            return;
        const size_t  from   = static_cast<size_t>( _pathCursor ) % count;
        const float32 length = float3::getDistance( points[from], points[( from + 1 ) % count] );
        _pathCursor += length > MathUtil::kEpsilon ? speed * deltaTime / length : 1.0f;
        while ( _pathCursor >= static_cast<float32>( count ) )
        {
            _pathCursor -= static_cast<float32>( count );
        }
        const float32 entryLeft = MathUtil::max( 0.0f, 1.0f - _age / kEntryTime );
        const float3  next      = center + samplePath( points, _pathCursor ) + _entryOffset * entryLeft;
        _velocity               = ( next - _position ) * ( 1.0f / deltaTime );
        _position               = next;
    }

    float3 CaptureSeat::computeReleaseVelocity( CaptureReleaseMode mode, const float3& center, const float3& aim, float32 speed ) const
    {
        float3 direction{};
        switch ( mode )
        {
            case CaptureReleaseMode::Tangent:
            {
                // 곡선의 속도를 그대로 넘긴다. 아직 돌지 않았으면 조준 방향이다.
                if ( _velocity.getLengthSquared() > MathUtil::kEpsilon )
                    return _velocity;
                direction = aim;
                break;
            }
            case CaptureReleaseMode::Aim:
            {
                direction = aim;
                break;
            }
            case CaptureReleaseMode::Return:
            {
                direction = _incomingVelocity * -1.0f;
                break;
            }
            case CaptureReleaseMode::Burst:
            {
                direction = _position - center;
                break;
            }
        }
        return direction.normalizedOr( aim, MathUtil::kEpsilon ) * speed;
    }
} // namespace sw
