#include "pch.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"

#include "Core/Base/atomic.h"
#include "Core/Delegate/Subscription.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{

    /** @brief 게임 시간 배율입니다(1 = 실시간). 에디터 툴바 · 콘솔 `timescale` 도 이 값을 바꿉니다. */
    SW_GLOBAL_VARIABLE_RANGE( float32, gv_timeScale, 1.0f, "게임 시간 배율 (1=실시간, 0.25=슬로 모션, 0=멈춤)", GameTimeScaleSubsystem::kMinScale, GameTimeScaleSubsystem::kMaxScale );

    GameTimeScaleSubsystem::GameTimeScaleSubsystem()
        : _arrPauseRequestCount{}
        , _worldTimeShareCount{ 0 }
        , _unscaledDeltaSeconds{ -1.0f }
        , _stepHandler{}
        , _pauseSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &GameTimeScaleSubsystem::releasePauseRequest, this ) }
        , _worldTimeShareSubscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &GameTimeScaleSubsystem::releaseWorldTimeShare, this ) }
    {
    }

    float32 GameTimeScaleSubsystem::get() const
    {
        return isPaused() ? 0.0f : getSetting();
    }

    float32 GameTimeScaleSubsystem::getSetting() const
    {
        return gv_timeScale; // 범위는 정의가 지킨다(`SW_GLOBAL_VARIABLE_RANGE`), `set` 은 받은 값을 자른다
    }

    bool GameTimeScaleSubsystem::isPaused() const
    {
        if ( _arrPauseRequestCount[static_cast<uint32>( GamePauseReason::Host )].load( std::memory_order_relaxed ) > 0 )
            return true;
        const bool bPlayerPause = _arrPauseRequestCount[static_cast<uint32>( GamePauseReason::Player )].load( std::memory_order_relaxed ) > 0;
        return bPlayerPause && _worldTimeShareCount.load( std::memory_order_relaxed ) == 0;
    }

    void GameTimeScaleSubsystem::set( float32 scale ) // NOLINT(readability-make-member-function-const): 전역 배율(`gv_timeScale`)을 바꾸는 쓰기다 — const 참조로 부를 수 있으면 안 된다
    {
        // 바깥 입력(에디터 툴바 · 콘솔)은 범위로 자르고 받는다. 자른 뒤에도 범위 밖인 값은 NaN 뿐이다.
        if ( gv_timeScale.trySet( MathUtil::clamp( scale, kMinScale, kMaxScale ) ) == false )
            SW_LOG_ERROR_ID( "GameTimeScaleSubsystem.ScaleRefused", "시간 배율 %# 은 수가 아니라 받지 않는다 - 배율은 %# 그대로다", scale, getSetting() );
    }

    Subscription GameTimeScaleSubsystem::addPauseRequest( GamePauseReason reason )
    {
        _arrPauseRequestCount[static_cast<uint32>( reason )].fetch_add( 1, std::memory_order_relaxed );
        return _pauseSubscriptionTarget.makeSubscription( static_cast<uint64>( reason ) );
    }

    void GameTimeScaleSubsystem::releasePauseRequest( uint64 reason )
    {
        if ( reason >= kGamePauseReasonCount )
            FatalFormat::reportFatalError( "GameTimeScaleSubsystem: pause subscription carries reason %# outside GamePauseReason", reason );
        releaseCount( _arrPauseRequestCount[reason], "pause request" );
    }

    void GameTimeScaleSubsystem::releaseCount( atomic<uint32>& count, const utf8* pWhat )
    {
        // 0 에서 빼면 0xFFFFFFFF 가 되어 `isPaused` 가 영영 참이다. 걸지 않은 것을 푼 것은 장부가 깨진 것이라 이어 가지 않는다.
        uint32 current = count.load( std::memory_order_relaxed );
        do
        {
            if ( current == 0 )
                FatalFormat::reportFatalError( "GameTimeScaleSubsystem: a %# is released more often than it was added", pWhat );
        } while ( count.compare_exchange_weak( current, current - 1, std::memory_order_relaxed, std::memory_order_relaxed ) == false );
    }

    Subscription GameTimeScaleSubsystem::shareWorldTime()
    {
        _worldTimeShareCount.fetch_add( 1, std::memory_order_relaxed );
        return _worldTimeShareSubscriptionTarget.makeSubscription( 0 );
    }

    void GameTimeScaleSubsystem::releaseWorldTimeShare( [[maybe_unused]] uint64 unusedID )
    {
        releaseCount( _worldTimeShareCount, "world time share" );
    }

    uint32 GameTimeScaleSubsystem::getPauseRequestCount() const
    {
        uint32 count = 0;
        for ( const atomic<uint32>& reasonCount : _arrPauseRequestCount )
        {
            count += reasonCount.load( std::memory_order_relaxed );
        }
        return count;
    }

    void GameTimeScaleSubsystem::setUnscaledDeltaTime( RealSeconds deltaTime )
    {
        _unscaledDeltaSeconds = MathUtil::max( deltaTime.count(), 0.0f );
    }

    RealSeconds GameTimeScaleSubsystem::getUnscaledDeltaTime() const
    {
        // 적은 적이 없는 값을 다른 시간(벽시계 · 배율 걸린 경과)으로 대신하지 않는다 — 대신하면 녹화와 재생이 다른 시간을 읽는다.
        SW_ASSERT( _unscaledDeltaSeconds >= 0.0f );
#if !defined( SW_DO_CHECKS )
        // 단언이 없는 구성에서도 적지 않은 값(-1)을 경과로 내보내지 않는다 — 음수 경과는 움직임을 조용히 멈추거나 거꾸로 돌린다.
        if ( _unscaledDeltaSeconds < 0.0f )
            FatalFormat::reportFatalError( "GameTimeScaleSubsystem::getUnscaledDeltaTime before setUnscaledDeltaTime (Engine::beginFrame or the test must set it)" );
#endif
        return RealSeconds{ _unscaledDeltaSeconds };
    }

    // 정지 요청 · 이번 프레임의 실제 경과.
    SW_ENGINE_SUBSYSTEM_SLOT( GameTimeScaleSubsystem );
    SW_ENGINE_SUBSYSTEM( GameTimeScaleSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
