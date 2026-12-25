#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaShipPoseTrack.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSimulation.h"

namespace sw
{
    namespace
    {
        struct SeaShipPoseTrackInternal
        {
            static constexpr int32   kSampleCapacity = 16;    ///< 0.1 초 간격으로 약 1.6 초
            static constexpr float32 kMaxShipSpeed   = 64.0f; ///< 이보다 빠르게 옮겨 간 표본은 순간이동이다(m/s, `SeaShipSnapshot::_speed` 의 범위)
        };
    } // namespace

    void SeaShipPoseTrack::clear()
    {
        for ( InterpolationBuffer<SeaShipTrackPose>& buffer : _arrBuffer )
        {
            buffer.clear();
        }
        _renderClock.reset();
    }

    void SeaShipPoseTrack::observe( uint32 serverTick, Duration sampleInterval, const SeaPose& player, const SeaPose& enemy )
    {
        using Internal = SeaShipPoseTrackInternal;
        if ( _renderClock.hasSample() && serverTick < _renderClock.getNewestTick() )
            clear();
        const bool     bFirst       = _renderClock.hasSample() == false;
        const uint32   elapsedTicks = bFirst ? 1u : MathUtil::max( serverTick - _renderClock.getNewestTick(), 1u );
        const float32  reach        = Internal::kMaxShipSpeed * static_cast<float32>( elapsedTicks ) * NetClock::kTickStep;
        const SeaPose* pArrPose[]   = { &player, &enemy };
        for ( int32 ship = 0; ship < kShipCount; ++ship )
        {
            const SeaPose&    pose     = *pArrPose[ship];
            SeaShipTrackPose& newest   = _arrNewest[ship];
            const float3      position = float3{ pose._position._x, 0.0f, pose._position._y };
            if ( bFirst )
                _arrBuffer[ship].initialize( Internal::kSampleCapacity );
            else if ( ( position - newest._position ).getLength() > reach )
                ++newest._jumpCount;
            newest._position = position;
            newest._yaw      = OrientationUtil::computeYaw( float3{ pose._forward._x, 0.0f, pose._forward._y } );
            _arrBuffer[ship].insert( serverTick, newest, true );
        }
        _renderClock.setSampleInterval( sampleInterval );
        _renderClock.observeSample( serverTick );
    }

    void SeaShipPoseTrack::follow( const NetClock& clock )
    {
        _renderClock.follow( clock );
        for ( InterpolationBuffer<SeaShipTrackPose>& buffer : _arrBuffer )
        {
            buffer.removeConsumed( _renderClock.getRenderTick() );
        }
    }

    optional<SeaShipTrackPose> SeaShipPoseTrack::findPose( int32 ship ) const
    {
        using Sample         = InterpolationBuffer<SeaShipTrackPose>::Sample;
        const Sample*  pFrom = nullptr;
        const Sample*  pTo   = nullptr;
        NetSampleRatio ratio = NetSampleRatio::makeHeld();
        // 첫 표본보다 앞이면 첫 표본 자리에 세운다.
        if ( _arrBuffer[ship].findBracket( _renderClock.getRenderTick(), pFrom, pTo, ratio ) == InterpolationBracketKind::Empty )
            return nullopt;
        ratio.breakAt( pFrom->_value._jumpCount, pTo->_value._jumpCount );
        SeaShipTrackPose pose = pFrom->_value;
        pose._position        = ratio.interpolate( pFrom->_value._position, pTo->_value._position );
        pose._yaw             = ratio.interpolateAngle( pFrom->_value._yaw, pTo->_value._yaw );
        return optional<SeaShipTrackPose>{ pose };
    }
} // namespace sw
