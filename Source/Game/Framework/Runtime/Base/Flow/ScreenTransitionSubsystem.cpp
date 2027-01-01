#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    /** @brief 0 나눗셈을 막는 구간 길이의 하한입니다. */
    constexpr Duration kMinFade = Duration::fromMilliseconds( 1 );

    // ------------------------------------------------------------------------------
    // 1) ScreenTransitionSubsystem::Fade
    // ------------------------------------------------------------------------------

    ScreenTransitionSubsystem::Fade::Fade()
        : _effect{}
        , _seconds{ kMinFade.toSecondsFloat32() }
        , _elapsed{ 0.0f }
        , _startAlpha{ 0.0f }
        , _alpha{ 0.0f }
        , _phase{ FadePhase::Idle }
    {
    }

    void ScreenTransitionSubsystem::Fade::beginPhase( FadePhase phase, const ScreenEffectDef& effect, float32 seconds, float32 startAlpha )
    {
        _effect     = effect;
        _seconds    = MathUtil::max( seconds, kMinFade.toSecondsFloat32() );
        _elapsed    = 0.0f;
        _startAlpha = startAlpha;
        _alpha      = startAlpha;
        _phase      = phase;
    }

    void ScreenTransitionSubsystem::Fade::beginFadeOut( const ScreenEffectDef& effect )
    {
        // 지금 덮은 비율에서 잇는다 - 다 덮인 화면에서 새 전환을 걸어도(전환 액션이 또 전환을 건다) 드러났다 덮이지 않는다.
        beginPhase( FadePhase::FadingOut, effect, effect._duration.toSecondsFloat32() * ( 1.0f - _alpha ), _alpha );
    }

    void ScreenTransitionSubsystem::Fade::beginFadeIn( const ScreenEffectDef& effect )
    {
        beginPhase( FadePhase::FadingIn, effect, effect._duration.toSecondsFloat32(), 1.0f );
    }

    void ScreenTransitionSubsystem::Fade::update( float32 deltaTime )
    {
        const bool bMoving = _phase == FadePhase::FadingOut || _phase == FadePhase::FadingIn;
        if ( bMoving == false )
            return;

        _elapsed += deltaTime;
        const float32 t      = MathUtil::saturate( _elapsed / _seconds );
        const float32 target = _phase == FadePhase::FadingOut ? 1.0f : 0.0f;
        if ( t >= 1.0f )
        {
            _alpha = target;
            _phase = _phase == FadePhase::FadingOut ? FadePhase::HoldBlack : FadePhase::Idle;
            return;
        }
        _alpha = MathUtil::lerp( _startAlpha, target, _effect.evaluateProgress( t ) );
    }

    // ------------------------------------------------------------------------------
    // 2) ScreenTransitionSubsystem
    // ------------------------------------------------------------------------------

    ScreenTransitionSubsystem::ScreenTransitionSubsystem()
        : _fade{}
        , _pendingAction{}
        , _revealEffect{}
        , _phase{ FadePhase::Idle }
        , _arrReserved{ 0 }
    {
    }

    expected<void> ScreenTransitionSubsystem::beginTransition( Delegate<void()> onExecute, const ScreenEffectDef& coverEffect, const ScreenEffectDef& revealEffect )
    {
        expected<void> covered = beginCover( coverEffect );
        if ( covered.has_value() == false )
            return covered;
        _pendingAction = std::move( onExecute );
        _revealEffect  = revealEffect;
        return {};
    }

    expected<void> ScreenTransitionSubsystem::beginCover( const ScreenEffectDef& effect )
    {
        if ( _phase == FadePhase::FadingOut )
            return unexpected( Error{ Error::Type::AlreadyExists, "a screen transition is fading out and its action has not run yet" } );
        _pendingAction = nullptr;
        _revealEffect.reset();
        _phase = FadePhase::FadingOut;
        _fade.beginFadeOut( effect );
        SW_LOG_INFO_ID( "ScreenTransition.BeginScreenTransitionFadeOutDuration", "Begin ScreenTransition (FadeOut duration=%#s)", effect._duration.toSecondsFloat32() );
        return {};
    }

    void ScreenTransitionSubsystem::reveal( const ScreenEffectDef& effect )
    {
        if ( _phase == FadePhase::FadingOut )
        {
            _revealEffect = effect; // 다 덮인 뒤에 드러낸다
            return;
        }
        if ( _phase != FadePhase::HoldBlack )
            return;
        _phase = FadePhase::FadingIn;
        _fade.beginFadeIn( effect );
    }

    void ScreenTransitionSubsystem::update( float32 deltaTime )
    {
        _fade.update( deltaTime );

        if ( _phase == FadePhase::FadingOut )
        {
            if ( _fade.getPhase() == FadePhase::HoldBlack )
            {
                _phase = FadePhase::HoldBlack;
                SW_LOG_TRACE_ID( "ScreenTransition.ScreenTransitionFadeOutCompleteExecuting", "ScreenTransition: FadeOut complete, executing transition action." );

                if ( _pendingAction.isBound() == true )
                {
                    // 사본으로 부른다. 액션이 그 안에서 `beginTransition()` 을 부르면
                    // `_pendingAction` 이 실행 중에 갈린다. 지금 돌고 있는 델리게이트를
                    // 밟는 것이다. "다음 맵을 읽고, 그 맵이 또 전환을 건다" 는 흔한 흐름이다.
                    const Delegate<void()> action = _pendingAction;
                    action();
                }

                // 액션이 그 안에서 새 전환을 시작했을 수 있다. 그러면 `reveal` 이 그 전환의 효과를
                // 덮어쓴다. 내가 두고 간 상태 그대로이고 드러낼 효과가 정해졌을 때만 잇는다.
                const bool bReveal = _phase == FadePhase::HoldBlack && _revealEffect.has_value();
                if ( bReveal )
                    reveal( *_revealEffect );
            }
        }
        else if ( _phase == FadePhase::FadingIn && _fade.getPhase() == FadePhase::Idle )
        {
            _phase = FadePhase::Idle;
            SW_LOG_INFO_ID( "ScreenTransition.ScreenTransitionTransitionCompleteRestoring", "ScreenTransition: Transition complete." );
        }
    }

    void ScreenTransitionSubsystem::fadeInFromBlack( const ScreenEffectDef& effect )
    {
        const bool bCovering = _phase == FadePhase::FadingOut || _phase == FadePhase::HoldBlack;
        if ( bCovering == false )
            _fade.beginFadeIn( effect );
    }

    void ScreenTransitionSubsystem::reset()
    {
        _phase         = FadePhase::Idle;
        _pendingAction = nullptr;
        _revealEffect.reset();
        _fade = Fade{};
    }
} // namespace sw
