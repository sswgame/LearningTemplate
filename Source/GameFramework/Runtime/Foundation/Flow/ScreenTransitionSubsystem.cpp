#include "pch.h"

#include "GameFramework/Runtime/Foundation/Flow/ScreenTransitionSubsystem.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    /** @brief 0 나눗셈을 막는 페이드 길이의 하한입니다. */
    constexpr Duration kMinFadeDuration = Duration::fromMilliseconds( 1 );

    // ------------------------------------------------------------------------------
    // 1) ScreenFade
    // ------------------------------------------------------------------------------

    ScreenFade::ScreenFade()
        : _durationSeconds{ kDefaultFadeDuration }
        , _elapsed{ 0.0f }
        , _alpha{ 0.0f }
        , _phase{ FadePhase::Idle }
        , _bFinished{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void ScreenFade::beginFadeOut( Duration duration )
    {
        // 지금 어둡기에서 잇는다 - 까만 화면에서 새 전환을 걸어도(전환 액션이 또 전환을 건다) 밝아졌다 어두워지지 않는다.
        _phase           = FadePhase::FadingOut;
        _durationSeconds = duration < kMinFadeDuration ? kMinFadeDuration : duration;
        _elapsed         = _alpha * static_cast<float32>( _durationSeconds.toSeconds() );
        _bFinished       = SW_FALSE;
    }

    void ScreenFade::beginFadeIn( Duration duration )
    {
        _phase           = FadePhase::FadingIn;
        _durationSeconds = duration < kMinFadeDuration ? kMinFadeDuration : duration;
        _elapsed         = 0.0f;
        _alpha           = 1.0f;
        _bFinished       = SW_FALSE;
    }

    void ScreenFade::update( float32 deltaTime )
    {
        if ( _phase == FadePhase::Idle )
            return;

        _elapsed += deltaTime;
        const float32 t = MathUtil::saturate( _elapsed / static_cast<float32>( _durationSeconds.toSeconds() ) );

        if ( _phase == FadePhase::FadingOut )
        {
            _alpha = t;
            if ( t >= 1.0f )
            {
                _phase     = FadePhase::HoldBlack;
                _alpha     = 1.0f;
                _bFinished = SW_TRUE;
            }
        }
        else if ( _phase == FadePhase::FadingIn )
        {
            _alpha = 1.0f - t;
            if ( t >= 1.0f )
            {
                _phase     = FadePhase::Idle;
                _alpha     = 0.0f;
                _bFinished = SW_TRUE;
            }
        }
        else if ( _phase == FadePhase::HoldBlack )
            _alpha = 1.0f;
    }

    bool ScreenFade::isFinished() const
    {
        return _bFinished == SW_TRUE;
    }

    // ------------------------------------------------------------------------------
    // 2) ScreenTransitionSubsystem
    // ------------------------------------------------------------------------------

    ScreenTransitionSubsystem::ScreenTransitionSubsystem()
        : _fade{}
        , _pendingAction{}
        , _pendingFadeInDuration{ kDefaultFadeDuration }
        , _phase{ Phase::None }
        , _arrReserved{ 0 }
    {
    }

    expected<void> ScreenTransitionSubsystem::beginTransition( Delegate<void()> onExecute, Duration fadeOutDuration, Duration fadeInDuration )
    {
        if ( _phase == Phase::FadeOut )
            return unexpected( Error{ ErrorKind::AlreadyExists, "a screen transition is fading out and its action has not run yet" } );
        _pendingAction         = std::move( onExecute );
        _pendingFadeInDuration = fadeInDuration;
        _phase                 = Phase::FadeOut;
        _fade.beginFadeOut( fadeOutDuration );
        SW_LOG_INFO_ID( "ScreenTransition.BeginScreenTransitionFadeOutDuration", "Begin ScreenTransition (FadeOut duration=%#s)", static_cast<float32>( fadeOutDuration.toSeconds() ) );
        return {};
    }

    void ScreenTransitionSubsystem::update( float32 deltaTime )
    {
        _fade.update( deltaTime );

        if ( _phase == Phase::FadeOut )
        {
            if ( _fade.getPhase() == FadePhase::HoldBlack )
            {
                _phase = Phase::Loading;
                SW_LOG_TRACE_ID( "ScreenTransition.ScreenTransitionFadeOutCompleteExecuting", "ScreenTransition: FadeOut complete, executing transition action." );

                if ( _pendingAction.isBound() == true )
                {
                    // 사본으로 부른다. 액션이 그 안에서 `beginTransition()` 을 부르면
                    // `_pendingAction` 이 실행 중에 갈린다. 지금 돌고 있는 델리게이트를
                    // 밟는 것이다. "다음 맵을 읽고, 그 맵이 또 전환을 건다" 는 흔한 흐름이다.
                    const Delegate<void()> action = _pendingAction;
                    action();
                }

                // 액션이 그 안에서 새 전환을 시작했을 수 있다. 그러면 이 아래 두 줄이
                // 그 전환을 통째로 덮어써서, 새로 건 페이드 아웃이 곧바로 페이드 인으로
                // 바뀌고 그쪽 액션은 영영 안 불린다. 내가 두고 간 상태 그대로일 때만 잇는다.
                if ( _phase != Phase::Loading )
                    return;

                _phase = Phase::FadeIn;
                _fade.beginFadeIn( _pendingFadeInDuration );
            }
        }
        else if ( _phase == Phase::FadeIn )
        {
            if ( _fade.getPhase() == FadePhase::Idle )
            {
                _phase = Phase::None;
                SW_LOG_INFO_ID( "ScreenTransition.ScreenTransitionTransitionCompleteRestoring", "ScreenTransition: Transition complete." );
            }
        }
    }

    void ScreenTransitionSubsystem::fadeInFromBlack( Duration duration )
    {
        if ( _phase == Phase::FadeOut )
            return;
        _fade.beginFadeIn( duration );
    }

    void ScreenTransitionSubsystem::reset()
    {
        _phase         = Phase::None;
        _pendingAction = nullptr;
        _fade          = ScreenFade{};
    }
} // namespace sw
