#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Core/Log/Logger.h"

namespace sw
{
    SceneTimeClocks::SceneTimeClocks()
        : _clocks{}
        , _frameTimes{}
        , _pauseSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &SceneTimeClocks::releasePauseRequest, this ) }
        , _hostDelta{}
        , _extraStepTotal{ 0 }
        , _worldStepCount{ 1 }
        , _totalStepCount{ 1 }
        , _bExtraStep{ SW_FALSE }
    {
        Clock world{};
        world._bUsed = SW_TRUE;
        _clocks.push_back( world );
        Clock defaultGroup{};
        defaultGroup._parent = kWorldClock;
        defaultGroup._bUsed  = SW_TRUE;
        _clocks.push_back( defaultGroup );
        _frameTimes.resize( _clocks.size() );
    }

    bool SceneTimeClocks::setScale( uint16 clock, float32 scale )
    {
        if ( isScaleInRange( scale ) == false || isUsed( clock ) == false )
            return false;
        _clocks[clock]._scale = scale;
        return true;
    }

    float32 SceneTimeClocks::getScale( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _clocks[clock]._scale;
    }

    float32 SceneTimeClocks::computeScale( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        float32 scale = 1.0f;
        for ( uint16 index = clock;; index = _clocks[index]._parent )
        {
            const Clock& node = _clocks[index];
            if ( node._pauseCount > 0 )
                return 0.0f;
            scale *= node._scale;
            if ( index == kWorldClock )
                return scale;
        }
    }

    Subscription SceneTimeClocks::addPauseRequest( uint16 clock )
    {
        SW_ASSERT( isUsed( clock ) );
        ++_clocks[clock]._pauseCount;
        return _pauseSubscriptions.issue( ( static_cast<uint64>( _clocks[clock]._generation ) << 32 ) | clock );
    }

    void SceneTimeClocks::releasePauseRequest( uint64 token )
    {
        const uint16 clock      = static_cast<uint16>( token );
        const uint32 generation = static_cast<uint32>( token >> 32 );
        if ( isUsed( clock ) == false || _clocks[clock]._generation != generation )
            return; // 지운 시계의 요청
        SW_ASSERT( _clocks[clock]._pauseCount > 0 );
        --_clocks[clock]._pauseCount;
    }

    uint16 SceneTimeClocks::addClock( uint16 parent )
    {
        SW_ASSERT( isUsed( parent ) );
        uint16 clock = kDefaultGroupClock + 1;
        while ( isUsed( clock ) )
        {
            ++clock;
        }
        SW_ASSERT( clock < kInheritClock ); // 번호는 uint16 이고 끝 값은 "물려받음" 이다
        if ( clock == _clocks.size() )
            _clocks.push_back( Clock{} );

        Clock& node          = _clocks[clock];
        node._elapsedSeconds = _clocks[kWorldClock]._elapsedSeconds;
        node._scale          = 1.0f;
        node._frameScale     = _clocks[kWorldClock]._frameScale;
        node._stepCount      = _worldStepCount; // 프레임 도중에 더한 시계는 남은 세계 걸음을 세계처럼 든다
        node._extraStepCount = 0;
        node._rewindDelta    = GameSeconds{};
        node._pauseCount     = 0;
        node._parent         = parent;
        node._bUsed          = SW_TRUE;
        return clock;
    }

    bool SceneTimeClocks::setParent( uint16 clock, uint16 parent )
    {
        const bool bRefused = clock <= kDefaultGroupClock || isUsed( clock ) == false || isUsed( parent ) == false;
        if ( bRefused )
            return false;
        for ( uint16 index = parent; index != kWorldClock; index = _clocks[index]._parent )
        {
            if ( index == clock )
                return false;
        }
        _clocks[clock]._parent = parent;
        return true;
    }

    uint16 SceneTimeClocks::getParent( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _clocks[clock]._parent;
    }

    float64 SceneTimeClocks::getElapsedSeconds( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _clocks[clock]._elapsedSeconds;
    }

    void SceneTimeClocks::removeClock( uint16 clock )
    {
        SW_ASSERT( clock > kDefaultGroupClock && isUsed( clock ) );
        const uint16 parent = _clocks[clock]._parent;
        for ( Clock& node : _clocks )
        {
            if ( node._bUsed != SW_FALSE && node._parent == clock )
                node._parent = parent;
        }
        _clocks[clock]._bUsed = SW_FALSE;
        ++_clocks[clock]._generation;
    }

    uint32 SceneTimeClocks::computeStepCount( float32 scale )
    {
        // 오차는 봐 준다 — 곱 2.0000001 배속이 세 걸음이 되지 않게.
        return scale > 1.0f ? static_cast<uint32>( MathUtil::ceil( scale - MathUtil::kLooseEpsilon ) ) : 1u;
    }

    void SceneTimeClocks::beginFrame( GameSeconds hostDeltaTime )
    {
        prepareSteps( hostDeltaTime, false );
        beginStep( 0 );
    }

    uint32 SceneTimeClocks::beginUpdate( GameSeconds hostDeltaTime )
    {
        prepareSteps( hostDeltaTime, true );
        return _totalStepCount;
    }

    void SceneTimeClocks::prepareSteps( GameSeconds hostDeltaTime, bool bSplit )
    {
        _hostDelta          = hostDeltaTime;
        const bool bRunning = bSplit && hostDeltaTime > GameSeconds{};
        _worldStepCount     = bRunning ? computeStepCount( computeScale( kWorldClock ) ) : 1u;
        _totalStepCount     = _worldStepCount;
        for ( uint16 index = 0; index < getClockCount(); ++index )
        {
            Clock& clock = _clocks[index];
            if ( clock._bUsed == SW_FALSE )
                continue;
            clock._frameScale = computeScale( index );
            // 선 시계 · 되감는 시계도 세계 걸음은 든다(1 배속의 N 프레임이 델타 0 으로 N 번 도는 것과 같다).
            const uint32 ownCount = bRunning && clock._frameScale > 0.0f ? computeStepCount( clock._frameScale ) : 1u;
            clock._stepCount      = MathUtil::max( _worldStepCount, ownCount );
            _totalStepCount       = MathUtil::max( _totalStepCount, clock._stepCount );
        }
    }

    void SceneTimeClocks::endUpdate()
    {
        _bExtraStep = SW_FALSE;
        for ( TickFrameTime& time : _frameTimes )
        {
            time._bDone = false;
        }
    }

    void SceneTimeClocks::beginStep( uint32 stepIndex )
    {
        SW_ASSERT( stepIndex < _totalStepCount );
        // 세계 걸음은 첫 걸음부터 고르게 흩는다. 앞의 세계 걸음 수는 ceil( stepIndex * 세계 / 전체 ).
        const auto countWorldStepsBefore = [this]( uint32 index )
        { return ( index * _worldStepCount + _totalStepCount - 1u ) / _totalStepCount; };
        const uint32 worldBefore = countWorldStepsBefore( stepIndex );
        const bool   bWorldStep  = countWorldStepsBefore( stepIndex + 1u ) > worldBefore;
        const uint32 extraBefore = stepIndex - worldBefore;
        _bExtraStep              = bWorldStep ? SW_FALSE : SW_TRUE;
        if ( bWorldStep == false )
            ++_extraStepTotal;

        _frameTimes.resize( _clocks.size() );
        for ( uint16 index = 0; index < getClockCount(); ++index )
        {
            Clock& clock = _clocks[index];
            if ( clock._bUsed == SW_FALSE )
            {
                // 지운 시계를 아직 읽는 오브젝트(풀 효과)는 월드 시간을 따른다 — 옛 델타가 남지 않게.
                _frameTimes[index] = _frameTimes[kWorldClock];
                continue;
            }
            const bool     bTurn         = bWorldStep || extraBefore < clock._stepCount - _worldStepCount;
            const bool     bStepping     = bTurn && computeScale( index ) == clock._frameScale;
            const float32  stepScale     = bStepping ? clock._frameScale / static_cast<float32>( clock._stepCount ) : 0.0f;
            const float32  signedSeconds = _hostDelta.count() * stepScale;
            const float32  advanced      = signedSeconds > 0.0f ? signedSeconds : 0.0f; // NaN · 음수는 쌓지 않는다 — 한 번 섞이면 모든 주기가 멈춘다
            TickFrameTime& time          = _frameTimes[index];
            time._startSeconds           = clock._elapsedSeconds;
            clock._elapsedSeconds += static_cast<float64>( advanced );
            time._endSeconds   = clock._elapsedSeconds;
            time._deltaTime    = GameSeconds{ advanced };
            time._bDone        = bStepping == false;
            clock._rewindDelta = GameSeconds{ signedSeconds < 0.0f ? -signedSeconds : 0.0f };
            if ( bStepping && bWorldStep == false )
                ++clock._extraStepCount;
        }
    }

    bool SceneTimeClocks::isSteppedOut( uint16 clock ) const
    {
        return clock < _frameTimes.size() ? _frameTimes[clock]._bDone : _frameTimes[kWorldClock]._bDone;
    }

    GameSeconds SceneTimeClocks::computeStepDelta( uint16 clock, GameSeconds worldDelta ) const
    {
        return _totalStepCount > 1u ? getDelta( clock ) : worldDelta * getRelativeScale( clock );
    }

    uint64 SceneTimeClocks::getExtraStepCount( uint16 clock ) const
    {
        return isUsed( clock ) ? _clocks[clock]._extraStepCount : _clocks[kWorldClock]._extraStepCount;
    }

    GameSeconds SceneTimeClocks::getDelta( uint16 clock ) const
    {
        return clock < _frameTimes.size() ? _frameTimes[clock]._deltaTime : _frameTimes[kWorldClock]._deltaTime;
    }

    GameSeconds SceneTimeClocks::getRewindDelta( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _clocks[clock]._rewindDelta;
    }

    float32 SceneTimeClocks::getRelativeScale( uint16 clock ) const
    {
        if ( isUsed( clock ) == false )
            return 1.0f;
        const float32 world = _clocks[kWorldClock]._frameScale;
        const float32 own   = _clocks[clock]._frameScale;
        if ( own == world )
            return 1.0f;
        const bool bBothForward = world > 0.0f && own > 0.0f;
        return bBothForward ? own / world : 0.0f;
    }

    void SceneTimeClocks::collectFasterClocks( vector<uint16>& outClocks ) const
    {
        outClocks.clear();
        for ( uint16 index = 0; index < getClockCount(); ++index )
        {
            if ( isUsed( index ) && getRelativeScale( index ) > 1.0f )
                outClocks.push_back( index );
        }
    }
} // namespace sw
