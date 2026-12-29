#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/CaptureSeat.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct CaptureSeatInternal
        {
            static float3 getAimDirection( const CaptureSeat& /*seat*/, const float3& /*center*/, const float3& aim ) { return aim; }
            static float3 getReturnDirection( const CaptureSeat& seat, const float3& /*center*/, const float3& /*aim*/ ) { return seat._incomingVelocity * -1.0f; }
            static float3 getBurstDirection( const CaptureSeat& seat, const float3& center, const float3& /*aim*/ ) { return seat._position - center; }
        };
    } // namespace

    const CaptureReleaseModeInfo& CaptureReleaseModeInfo::get( CaptureReleaseMode mode )
    {
        using Internal = CaptureSeatInternal;
        // 접선은 곡선의 속도를 그대로 넘기고, 아직 돌지 않았으면 조준 방향이다.
        static constexpr auto kArrInfo = EnumArray<CaptureReleaseMode, CaptureReleaseModeInfo>::makeKeyed( {
            {CaptureReleaseMode::Tangent,    { &Internal::getAimDirection, true, false, false }},
            {    CaptureReleaseMode::Aim,    { &Internal::getAimDirection, false, true, false }},
            { CaptureReleaseMode::Return, { &Internal::getReturnDirection, false, true, false }},
            {  CaptureReleaseMode::Burst,  { &Internal::getBurstDirection, false, false, true }},
        } );
        return kArrInfo[mode];
    }

    float3 CaptureSeat::samplePath( const vector<float3>& listPoint, float32 cursor )
    {
        const size_t count = listPoint.size();
        if ( count == 0 )
            return float3{};
        const float32 bounded = MathUtil::max( 0.0f, cursor );
        const size_t  segment = static_cast<size_t>( bounded );
        const float32 ratio   = bounded - static_cast<float32>( segment );
        const float3& before  = listPoint[( segment + count - 1 ) % count];
        const float3& from    = listPoint[segment % count];
        const float3& to      = listPoint[( segment + 1 ) % count];
        const float3& after   = listPoint[( segment + 2 ) % count];
        return float3::catmullRom( before, from, to, after, ratio );
    }

    void CaptureSeat::seatAt( const vector<float3>& listPoint, const float3& center, const float3& position )
    {
        float32 bestDistance = MathUtil::kMaxFloat;
        for ( size_t index = 0; index < listPoint.size(); ++index )
        {
            const float32 distance = float3::getDistanceSquared( center + listPoint[index], position );
            if ( distance < bestDistance )
            {
                bestDistance = distance;
                _pathCursor  = static_cast<float32>( index );
            }
        }
        _position    = position;
        _entryOffset = listPoint.empty() ? float3{} : position - ( center + samplePath( listPoint, _pathCursor ) );
    }

    void CaptureSeat::advance( const vector<float3>& listPoint, const float3& center, float32 speed, float32 deltaTime )
    {
        const size_t count = listPoint.size();
        _age += deltaTime;
        if ( count == 0 || deltaTime <= 0.0f )
            return;
        const size_t  from   = static_cast<size_t>( _pathCursor ) % count;
        const float32 length = float3::getDistance( listPoint[from], listPoint[( from + 1 ) % count] );
        _pathCursor += length > MathUtil::kEpsilon ? speed * deltaTime / length : 1.0f;
        while ( _pathCursor >= static_cast<float32>( count ) )
        {
            _pathCursor -= static_cast<float32>( count );
        }
        const float32 entryLeft = MathUtil::max( 0.0f, 1.0f - _age / kEntryTime );
        const float3  next      = center + samplePath( listPoint, _pathCursor ) + _entryOffset * entryLeft;
        _velocity               = ( next - _position ) * ( 1.0f / deltaTime );
        _position               = next;
    }

    float3 CaptureSeat::computeReleaseVelocity( CaptureReleaseMode mode, const float3& center, const float3& aim, float32 speed ) const
    {
        const CaptureReleaseModeInfo& info = CaptureReleaseModeInfo::get( mode );
        if ( info._bKeepsOrbitVelocity && _velocity.getLengthSquared() > MathUtil::kEpsilon )
            return _velocity;
        return info._pComputeDirection( *this, center, aim ).normalizedOr( aim, MathUtil::kEpsilon ) * speed;
    }
} // namespace sw
