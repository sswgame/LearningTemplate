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
        node._rewindDelta    = GameSeconds{};
        node._pauseCount     = 0;
        node._parent         = parent;
        node._bUsed          = SW_TRUE;
        return clock;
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
                continue;
            const float32  signedSeconds = hostDeltaTime.count() * computeScale( index );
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
        const float32 worldSeconds = _listFrameTime[kWorldClock]._deltaTime.count();
        const float32 clockSeconds = getDelta( clock ).count();
        if ( clockSeconds == worldSeconds )
            return 1.0f; // 둘 다 0(프레임을 시작하지 않은 시계)이어도 받은 델타를 그대로 쓴다
        return worldSeconds > 0.0f ? clockSeconds / worldSeconds : 0.0f;
    }
} // namespace sw
