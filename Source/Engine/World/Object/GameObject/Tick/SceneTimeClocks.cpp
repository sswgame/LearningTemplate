#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"

#include "Core/Log/Logger.h"

namespace sw
{
    SceneTimeClocks::SceneTimeClocks()
        : _listClock{}
        , _listFrameTime{}
        , _pauseSubscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &SceneTimeClocks::releasePauseRequest, this ) }
    {
        Clock world{};
        world._bUsed = SW_TRUE;
        _listClock.push_back( world );
        Clock defaultGroup{};
        defaultGroup._parent = kWorldClock;
        defaultGroup._bUsed  = SW_TRUE;
        _listClock.push_back( defaultGroup );
        _listFrameTime.resize( _listClock.size() );
    }

    bool SceneTimeClocks::setScale( uint16 clock, float32 scale )
    {
        const bool bInRange = kMinScale <= scale && scale <= kMaxScale; // NaN 은 비교가 모두 거짓이라 걸린다
        if ( bInRange == false || isUsed( clock ) == false )
            return false;
        _listClock[clock]._scale = scale;
        return true;
    }

    float32 SceneTimeClocks::getScale( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _listClock[clock]._scale;
    }

    float32 SceneTimeClocks::computeScale( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        float32 scale = 1.0f;
        for ( uint16 index = clock;; index = _listClock[index]._parent )
        {
            const Clock& node = _listClock[index];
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
        ++_listClock[clock]._pauseCount;
        return _pauseSubscriptions.issue( ( static_cast<uint64>( _listClock[clock]._generation ) << 32 ) | clock );
    }

    void SceneTimeClocks::releasePauseRequest( uint64 token )
    {
        const uint16 clock      = static_cast<uint16>( token );
        const uint32 generation = static_cast<uint32>( token >> 32 );
        if ( isUsed( clock ) == false || _listClock[clock]._generation != generation )
            return; // 지운 시계의 요청
        SW_ASSERT( _listClock[clock]._pauseCount > 0 );
        --_listClock[clock]._pauseCount;
    }

    uint16 SceneTimeClocks::addClock( uint16 parent )
    {
        SW_ASSERT( isUsed( parent ) );
        uint16 clock = kDefaultGroupClock + 1;
        while ( isUsed( clock ) )
        {
            ++clock;
        }
        if ( clock == _listClock.size() )
            _listClock.push_back( Clock{} );

        Clock& node          = _listClock[clock];
        node._elapsedSeconds = _listClock[kWorldClock]._elapsedSeconds;
        node._scale          = 1.0f;
        node._frameScale     = _listClock[kWorldClock]._frameScale;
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
        for ( uint16 index = parent; index != kWorldClock; index = _listClock[index]._parent )
        {
            if ( index == clock )
                return false;
        }
        _listClock[clock]._parent = parent;
        return true;
    }

    uint16 SceneTimeClocks::getParent( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _listClock[clock]._parent;
    }

    float64 SceneTimeClocks::getElapsedSeconds( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _listClock[clock]._elapsedSeconds;
    }

    void SceneTimeClocks::removeClock( uint16 clock )
    {
        SW_ASSERT( clock > kDefaultGroupClock && isUsed( clock ) );
        const uint16 parent = _listClock[clock]._parent;
        for ( Clock& node : _listClock )
        {
            if ( node._bUsed != SW_FALSE && node._parent == clock )
                node._parent = parent;
        }
        _listClock[clock]._bUsed = SW_FALSE;
        ++_listClock[clock]._generation;
    }

    void SceneTimeClocks::beginFrame( GameSeconds hostDeltaTime )
    {
        _listFrameTime.resize( _listClock.size() );
        for ( uint16 index = 0; index < _listClock.size(); ++index )
        {
            Clock& clock = _listClock[index];
            if ( clock._bUsed == SW_FALSE )
            {
                // 지운 시계를 아직 읽는 오브젝트(풀 효과)는 월드 시간을 따른다 — 옛 델타가 남지 않게.
                _listFrameTime[index] = _listFrameTime[kWorldClock];
                continue;
            }
            clock._frameScale            = computeScale( index );
            const float32  signedSeconds = hostDeltaTime.count() * clock._frameScale;
            const float32  advanced      = signedSeconds > 0.0f ? signedSeconds : 0.0f; // NaN · 음수는 쌓지 않는다 — 한 번 섞이면 모든 주기가 멈춘다
            TickFrameTime& time          = _listFrameTime[index];
            time._startSeconds           = clock._elapsedSeconds;
            clock._elapsedSeconds += static_cast<float64>( advanced );
            time._endSeconds   = clock._elapsedSeconds;
            time._deltaTime    = GameSeconds{ advanced };
            clock._rewindDelta = GameSeconds{ signedSeconds < 0.0f ? -signedSeconds : 0.0f };
        }
    }

    GameSeconds SceneTimeClocks::getDelta( uint16 clock ) const
    {
        return clock < _listFrameTime.size() ? _listFrameTime[clock]._deltaTime : _listFrameTime[kWorldClock]._deltaTime;
    }

    GameSeconds SceneTimeClocks::getRewindDelta( uint16 clock ) const
    {
        SW_ASSERT( isUsed( clock ) );
        return _listClock[clock]._rewindDelta;
    }

    float32 SceneTimeClocks::getRelativeScale( uint16 clock ) const
    {
        if ( isUsed( clock ) == false )
            return 1.0f;
        const float32 world = _listClock[kWorldClock]._frameScale;
        const float32 own   = _listClock[clock]._frameScale;
        if ( own == world )
            return 1.0f;
        const bool bBothForward = world > 0.0f && own > 0.0f;
        return bBothForward ? own / world : 0.0f;
    }
} // namespace sw
