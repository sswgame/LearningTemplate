#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/NetPoseTrack.h"

#include "Core/Base/Duration.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct NetPoseTrackInternal
        {
            static constexpr int32   kSampleCapacity = 16;   ///< 0.1 초 간격으로 약 1.6 초
            static constexpr float32 kJumpMargin     = 2.0f; ///< 틱 반올림 · 밀려난 걸음을 순간이동으로 보지 않는 여유
        };
    } // namespace

    NetPoseTrack::NetPoseTrack()
        : _listSlot{}
        , _renderClock{}
        , _previousTick{ 0 }
        , _secondsSinceSample{ 0.0f }
        , _bTickPending{ SW_FALSE }
    {
    }

    void NetPoseTrack::clear()
    {
        _listSlot.clear();
        _renderClock.reset();
        _previousTick       = 0;
        _secondsSinceSample = 0.0f;
        _bTickPending       = SW_FALSE;
    }

    bool NetPoseTrack::beginSample( uint32 serverTick, Duration sampleInterval )
    {
        if ( _renderClock.hasSample() )
        {
            const uint32 newestTick = _renderClock.getNewestTick();
            if ( serverTick == newestTick )
                return false;
            if ( serverTick < newestTick )
                clear();
            else
                _previousTick = newestTick;
        }
        _renderClock.setSampleInterval( sampleInterval );
        _renderClock.observeSample( serverTick );
        _bTickPending = SW_TRUE;
        return true;
    }

    void NetPoseTrack::observe( size_t slot, const float3& position, float32 yaw, float32 moveSpeed )
    {
        using Internal = NetPoseTrackInternal;
        SW_ASSERT( _renderClock.hasSample() );
        if ( slot >= _listSlot.size() )
            _listSlot.resize( slot + 1 );
        Slot&        entry      = _listSlot[slot];
        const uint32 serverTick = _renderClock.getNewestTick();
        const bool   bContinued = entry._buffer.isEmpty() == false && entry._newestTick == _previousTick;
        if ( bContinued == false )
        {
            entry._buffer.initialize( Internal::kSampleCapacity );
        }
        else
        {
            const float32 reach = moveSpeed * Internal::kJumpMargin * static_cast<float32>( serverTick - _previousTick ) * NetClock::kTickStep;
            if ( ( position - entry._newest._position ).getLength() > reach )
                ++entry._newest._jumpCount;
        }
        entry._newest._position = position;
        entry._newest._yaw      = yaw;
        entry._newestTick       = serverTick;
        entry._buffer.insert( serverTick, entry._newest, true );
    }

    void NetPoseTrack::follow( NetClock& clock )
    {
        if ( _renderClock.hasSample() == false )
            return;
        if ( _bTickPending == SW_TRUE )
            clock.observe( _renderClock.getNewestTick() );
        _bTickPending = SW_FALSE;
        _renderClock.follow( clock );
        _secondsSinceSample = MathUtil::max( 0.0f, static_cast<float32>( clock.getServerTick() - static_cast<float64>( _renderClock.getNewestTick() ) ) * NetClock::kTickStep );
        for ( Slot& slot : _listSlot )
        {
            slot._buffer.removeConsumed( _renderClock.getRenderTick() );
        }
    }

    optional<NetTrackPose> NetPoseTrack::findPose( size_t slot ) const
    {
        using Sample = InterpolationBuffer<NetTrackPose>::Sample;
        if ( slot >= _listSlot.size() )
            return nullopt;
        const Sample*  pFrom = nullptr;
        const Sample*  pTo   = nullptr;
        NetSampleRatio ratio = NetSampleRatio::makeHeld();
        // 첫 표본보다 앞이면 첫 표본 자리에 세운다.
        if ( _listSlot[slot]._buffer.findBracket( _renderClock.getRenderTick(), pFrom, pTo, ratio ) == InterpolationBracketKind::Empty )
            return nullopt;
        ratio.breakAt( pFrom->_value._jumpCount, pTo->_value._jumpCount );
        NetTrackPose pose = pFrom->_value;
        pose._position    = ratio.interpolate( pFrom->_value._position, pTo->_value._position );
        pose._yaw         = ratio.interpolateAngle( pFrom->_value._yaw, pTo->_value._yaw );
        return optional<NetTrackPose>{ pose };
    }
} // namespace sw
