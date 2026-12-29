#include "pch.h"

#include "Foundation/Network/Replication/NetClock.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        constexpr float64 kNetClockRounding = MathUtil::kCoarseEpsilon; ///< 프레임 길이를 더한 실수가 정수 틱 바로 아래에 걸린 것을 그 틱으로 본다
    } // namespace

    NetClock::NetClock()
        : _serverTick{ 0.0 }
        , _newestAge{ 0.0 }
        , _newestTick{ 0 }
        , _role{ NetPeerRole::Client }
        , _bObserved{ SW_FALSE }
    {
    }

    optional<uint32> NetClock::computeStride( Duration interval )
    {
        constexpr float32 kStrideTolerance = 1.0e-2f;
        const float32     stride           = interval.toSecondsFloat32() / kTickStep;
        const float32     rounded          = MathUtil::round( stride );
        if ( rounded < 1.0f || MathUtil::abs( stride - rounded ) > kStrideTolerance )
            return nullopt;
        return static_cast<uint32>( rounded );
    }

    void NetClock::reset( NetPeerRole role )
    {
        _serverTick = 0.0;
        _newestAge  = 0.0;
        _newestTick = 0;
        _role       = role;
        _bObserved  = SW_FALSE;
    }

    void NetClock::advance( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f || hasServerTick() == false )
            return;
        const float64 elapsed = static_cast<float64>( deltaTime ) / static_cast<float64>( kTickStep );
        if ( _role == NetPeerRole::Server )
        {
            _serverTick += MathUtil::min( elapsed, static_cast<float64>( kMaxTicksPerAdvance ) );
            return;
        }
        _newestAge += elapsed;
        const float64 ceiling = static_cast<float64>( _newestTick ) + ( kMaxLeadSeconds.toSeconds() / static_cast<float64>( kTickStep ) );
        _serverTick           = MathUtil::max( _serverTick, MathUtil::min( _serverTick + elapsed, ceiling ) );
    }

    void NetClock::observe( uint32 serverTick )
    {
        if ( _role == NetPeerRole::Server )
            return;
        if ( _bObserved == SW_FALSE || serverTick > _newestTick )
        {
            _newestTick = serverTick;
            _newestAge  = 0.0;
        }
        _serverTick = MathUtil::max( _serverTick, static_cast<float64>( serverTick ) );
        _bObserved  = SW_TRUE;
    }

    void NetClock::restore( float64 serverTick )
    {
        if ( _role == NetPeerRole::Server )
            _serverTick = serverTick;
    }

    float64 NetClock::getReceivedTick() const
    {
        return _role == NetPeerRole::Server ? _serverTick : static_cast<float64>( _newestTick ) + _newestAge;
    }

    uint32 NetClock::getWholeTick( uint32 stride ) const
    {
        return static_cast<uint32>( _serverTick + kNetClockRounding ) / stride;
    }

    NetRenderClock::NetRenderClock()
        : _settings{}
        , _renderTick{ kNoRenderTick }
        , _newestTick{ 0 }
        , _bHasSample{ SW_FALSE }
        , _bRendering{ SW_FALSE }
    {
    }

    void NetRenderClock::initialize( const NetRenderClockDesc& settings )
    {
        SW_ASSERT( settings._stride > 0 );
        _settings = settings;
        reset();
    }

    void NetRenderClock::reset()
    {
        _renderTick = kNoRenderTick;
        _newestTick = 0;
        _bHasSample = SW_FALSE;
        _bRendering = SW_FALSE;
    }

    void NetRenderClock::observeSample( uint32 tick )
    {
        _newestTick = _bHasSample == SW_TRUE ? MathUtil::max( _newestTick, tick ) : tick;
        _bHasSample = SW_TRUE;
    }

    Duration NetRenderClock::computeInterpolationDelay() const
    {
        return MathUtil::max( _settings._interpolationDelay, _settings._sampleInterval.scaledBy( kSampleIntervalsBehind ) );
    }

    void NetRenderClock::follow( const NetClock& clock )
    {
        if ( _bHasSample == SW_FALSE || clock.hasServerTick() == false )
            return;
        const float64 delayTicks = computeInterpolationDelay().toSeconds() / static_cast<float64>( NetClock::kTickStep );
        const float64 behind     = ( clock.getServerTick() - delayTicks ) / static_cast<float64>( _settings._stride );
        const float64 target     = MathUtil::min( behind, static_cast<float64>( _newestTick ) ); // 받은 표본을 지나치지 않는다(내다보지 않는다)
        _renderTick              = _bRendering == SW_TRUE ? MathUtil::max( _renderTick, target ) : target;
        _bRendering              = SW_TRUE;
    }
} // namespace sw
