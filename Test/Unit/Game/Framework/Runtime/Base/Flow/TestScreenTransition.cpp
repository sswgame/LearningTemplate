// ScreenTransitionTest — 화면 페이드와 전환 차례: 어둡기 곡선, 액션은 까만 화면에서 한 번, 액션 안의 새 전환, 초기화, 고정 프레임 시간에서 페이드가 걷히는 프레임 수(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Time/FrameTimestep.h"
#include "Core/Time/Clock.h"

#include "Game/Framework/Runtime/Base/Flow/ScreenTransitionSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestScreenTransition )

using namespace sw;

namespace
{
    /** @struct ScreenTransitionSubsystemTestAccess @brief `ScreenTransitionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScreenTransitionSubsystemTestAccess
    {
        static constexpr const utf8* kReset = "reset";

        static void reset( ScreenTransitionSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kReset ); }
    };

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

    /** @brief 길이 @p seconds 초의 화면 효과입니다(나머지는 기본값 — 검은 페이드, 직선). */
    ScreenEffectDef makeEffect( float64 seconds )
    {
        ScreenEffectDef effect{};
        effect._duration = Duration::fromSeconds( seconds );
        return effect;
    }

    struct TransitionTestState
    {
        ScreenTransitionSubsystem* _pManager{ nullptr };
        int32                      _actionCount{ 0 };
        int32                      _chainedCount{ 0 };
        float32                    _alphaAtAction{ -1.0f };
        int32                      _chainedAcceptedCount{ 0 };

        void onAction()
        {
            ++_actionCount;
            _alphaAtAction = _pManager->getFade().getOverlayAlpha();
        }

        void onChainedAction() { ++_chainedCount; }

        void onActionStartingAnother()
        {
            ++_actionCount;
            _chainedAcceptedCount += _pManager->beginTransition( SW_DELEGATE_METHOD( Delegate<void()>, &TransitionTestState::onChainedAction, this ), makeEffect( 1.0 ), makeEffect( 1.0 ) ).has_value() ? 1 : 0;
        }
    };

    /**
     * @brief 로딩 화면이 닫힌 뒤의 페이드 인(0.35 초, `ScreenEffectDef` 의 기본 길이)이 걷히기까지 돈 프레임 수입니다.
     * @details App 처럼 `FrameTimestep` 의 실제 경과(`_unscaledDeltaTime`)로 페이드를 민다(`GameSceneSubsystem::update`). 벽시계는 프레임마다 다르게 흐르게 둔다.
     */
    uint32 countFadeInFrames( float32 fixedFrameDelta, float32 timeScale, int64 wallStepMilliseconds )
    {
        ManualClock clock{ MonotonicMilliseconds{ 1000 } };
        FrameTimestep frameTimestep{ clock };
        frameTimestep.configure( FrameTimestep::Params{ 0.1f, 1.0f / 60.0f, 6, 8 } );
        frameTimestep.start();
        ScreenTransitionSubsystem transition;
        transition.fadeInFromBlack( makeEffect( 0.35 ) );
        uint32 frameCount = 0;
        while ( transition.getFade().getOverlayAlpha() > 0.0f && frameCount < 1000 )
        {
            clock.advance( sw::Duration::fromMilliseconds( wallStepMilliseconds + static_cast<int64>( frameCount % 3 ) * 7 ) );
            const FrameTimestep::Time frame = frameTimestep.advance( timeScale, RealSeconds{ fixedFrameDelta } );
            transition.update( frame._unscaledDeltaTime.count() );
            ++frameCount;
        }
        return frameCount;
    }
} // namespace

/** @brief [ScreenTransitionTest] 페이드: 어두워지면 검게 유지하고, 밝아지면 쉰다. 길이 0 은 다음 갱신에 끝난다 */
SW_TEST_CASE( ScreenTransitionTest, FadeCurve )
{
    ScreenTransitionSubsystem::Fade fade;
    SW_EXPECT_FALSE( fade.isBusy() );
    fade.beginFadeOut( makeEffect( 1.0 ) );
    fade.update( 0.25f );
    SW_EXPECT_NEAR( 0.25f, fade.getOverlayAlpha(), kTolerance );
    SW_EXPECT_TRUE( fade.getPhase() == FadePhase::FadingOut );
    fade.update( 1.0f );
    SW_EXPECT_TRUE( fade.getPhase() == FadePhase::HoldBlack );
    SW_EXPECT_NEAR( 1.0f, fade.getOverlayAlpha(), kTolerance );

    fade.update( 10.0f ); // 검은 채로 있다
    SW_EXPECT_NEAR( 1.0f, fade.getOverlayAlpha(), kTolerance );

    fade.beginFadeIn( makeEffect( 1.0 ) );
    fade.update( 0.25f );
    SW_EXPECT_NEAR( 0.75f, fade.getOverlayAlpha(), kTolerance );
    fade.update( 1.0f );
    SW_EXPECT_TRUE( fade.getPhase() == FadePhase::Idle );
    SW_EXPECT_NEAR( 0.0f, fade.getOverlayAlpha(), kTolerance );

    fade.beginFadeOut( makeEffect( 0.0 ) );
    fade.update( 0.01f );
    SW_EXPECT_TRUE( fade.getPhase() == FadePhase::HoldBlack );
}

/** @brief [ScreenTransitionTest] 어두워지는 도중 · 밝아지는 도중에 다시 어둡게 하면 지금 어둡기에서 잇는다(번쩍이지 않는다) */
SW_TEST_CASE( ScreenTransitionTest, FadeOutContinuesFromCurrentAlpha )
{
    ScreenTransitionSubsystem::Fade fade;
    fade.beginFadeOut( makeEffect( 1.0 ) );
    fade.update( 2.0f );
    fade.beginFadeIn( makeEffect( 1.0 ) );
    fade.update( 0.5f );
    SW_REQUIRE_TRUE( MathUtil::abs( fade.getOverlayAlpha() - 0.5f ) < kTolerance );

    fade.beginFadeOut( makeEffect( 1.0 ) );
    SW_EXPECT_NEAR( 0.5f, fade.getOverlayAlpha(), kTolerance );
    fade.update( 0.25f );
    SW_EXPECT_NEAR( 0.75f, fade.getOverlayAlpha(), kTolerance );
}

/** @brief [ScreenTransitionTest] 전환: 까매진 뒤 액션을 한 번 부르고 밝아진 뒤 끝난다 */
SW_TEST_CASE( ScreenTransitionTest, ActionRunsOnceAtBlack )
{
    ScreenTransitionSubsystem manager;
    TransitionTestState       testState;
    testState._pManager = &manager;
    SW_EXPECT_FALSE( manager.isBusy() );

    SW_REQUIRE_TRUE( manager.beginTransition( SW_DELEGATE_METHOD( Delegate<void()>, &TransitionTestState::onAction, &testState ), makeEffect( 1.0 ), makeEffect( 1.0 ) ).has_value() );
    SW_EXPECT_TRUE( manager.isBusy() );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::FadingOut );
    manager.update( 0.5f );
    SW_EXPECT_EQUAL( 0, testState._actionCount );

    manager.update( 0.5f );
    SW_EXPECT_EQUAL( 1, testState._actionCount );
    SW_EXPECT_NEAR( 1.0f, testState._alphaAtAction, kTolerance );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::FadingIn );

    manager.update( 0.5f );
    SW_EXPECT_TRUE( manager.isBusy() );
    manager.update( 0.5f );
    manager.update( 0.01f );
    SW_EXPECT_EQUAL( 1, testState._actionCount );
    SW_EXPECT_FALSE( manager.isBusy() );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::Idle );
}

/** @brief [ScreenTransitionTest] 액션 안에서 새 전환을 걸면 까만 채로 이어져 그 액션도 불린다(앞 전환의 밝아지기가 덮지 않는다) */
SW_TEST_CASE( ScreenTransitionTest, ActionMayStartAnotherTransition )
{
    ScreenTransitionSubsystem manager;
    TransitionTestState       testState;
    testState._pManager = &manager;
    SW_REQUIRE_TRUE( manager.beginTransition( SW_DELEGATE_METHOD( Delegate<void()>, &TransitionTestState::onActionStartingAnother, &testState ), makeEffect( 1.0 ), makeEffect( 1.0 ) ).has_value() );
    manager.update( 1.0f );
    SW_EXPECT_EQUAL( 1, testState._actionCount );
    SW_EXPECT_EQUAL( 1, testState._chainedAcceptedCount );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::FadingOut );
    SW_EXPECT_NEAR( 1.0f, manager.getFade().getOverlayAlpha(), kTolerance ); // 번쩍이지 않는다

    manager.update( 0.01f );
    SW_EXPECT_EQUAL( 1, testState._chainedCount );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::FadingIn );
}

/** @brief [ScreenTransitionTest] 초기화하면 액션을 부르지 않고 어둡기가 사라진다 */
SW_TEST_CASE( ScreenTransitionTest, ResetDropsPendingAction )
{
    ScreenTransitionSubsystem manager;
    TransitionTestState       testState;
    testState._pManager = &manager;
    SW_REQUIRE_TRUE( manager.beginTransition( SW_DELEGATE_METHOD( Delegate<void()>, &TransitionTestState::onAction, &testState ), makeEffect( 1.0 ), makeEffect( 1.0 ) ).has_value() );
    manager.update( 0.5f );
    ScreenTransitionSubsystemTestAccess::reset( manager );
    SW_EXPECT_FALSE( manager.isBusy() );
    manager.update( 5.0f );
    SW_EXPECT_EQUAL( 0, testState._actionCount );
    SW_EXPECT_NEAR( 0.0f, manager.getFade().getOverlayAlpha(), kTolerance );
}

/** @brief [ScreenTransitionTest] 어두워지는 중에 건 새 전환은 거절되고 앞 액션은 까만 화면에서 그대로 불린다 — 받으면 앞 액션을 덮어 잃는다 */
SW_TEST_CASE( ScreenTransitionTest, SecondTransitionDuringFadeOutDoesNotDropFirstAction )
{
    ScreenTransitionSubsystem manager;
    TransitionTestState       testState;
    testState._pManager = &manager;
    SW_REQUIRE_TRUE( manager.beginTransition( SW_DELEGATE_METHOD( Delegate<void()>, &TransitionTestState::onAction, &testState ), makeEffect( 1.0 ), makeEffect( 1.0 ) ).has_value() );
    manager.update( 0.5f );

    const expected<void> second = manager.beginTransition( SW_DELEGATE_METHOD( Delegate<void()>, &TransitionTestState::onChainedAction, &testState ), makeEffect( 1.0 ), makeEffect( 1.0 ) );
    SW_REQUIRE_FALSE( second.has_value() );
    SW_EXPECT_TRUE( second.error().type() == Error::Type::AlreadyExists );

    manager.update( 0.5f );
    SW_EXPECT_EQUAL( 1, testState._actionCount );
    SW_EXPECT_EQUAL( 0, testState._chainedCount );
    manager.update( 1.01f );
    SW_EXPECT_FALSE( manager.isBusy() );
}

/** @brief [ScreenTransitionTest] 어두워지는 중에 로딩 화면이 닫히며 밝히기를 청해도 전환의 액션은 까만 화면에서 불린다(옛 코드는 액션이 영영 불리지 않고 다음 전환도 거절됐다) */
SW_TEST_CASE( ScreenTransitionTest, FadeInRequestDoesNotStallAFadeOut )
{
    ScreenTransitionSubsystem manager;
    TransitionTestState       testState;
    testState._pManager = &manager;
    SW_REQUIRE_TRUE( manager.beginTransition( SW_DELEGATE_METHOD( Delegate<void()>, &TransitionTestState::onAction, &testState ), makeEffect( 1.0 ), makeEffect( 1.0 ) ).has_value() );
    manager.update( 0.5f );
    manager.fadeInFromBlack( makeEffect( 0.3 ) );
    manager.update( 0.5f );
    SW_EXPECT_EQUAL( 1, testState._actionCount );
    manager.update( 1.01f );
    SW_EXPECT_FALSE( manager.isBusy() );
    manager.fadeInFromBlack( makeEffect( 1.0 ) ); // 전환이 없으면 검은 화면에서 밝힌다
    SW_EXPECT_NEAR( 1.0f, manager.getFade().getOverlayAlpha(), kTolerance );
}

/** @brief [ScreenTransitionTest] 덮기는 `reveal` 이 올 때까지 덮은 채로 있고, 그동안 로딩 화면의 밝히기도 걷지 않는다. 덮는 중에 온 `reveal` 은 다 덮인 뒤에 드러낸다 */
SW_TEST_CASE( ScreenTransitionTest, CoverHoldsUntilReveal )
{
    ScreenTransitionSubsystem manager;
    manager.reveal( makeEffect( 1.0 ) ); // 덮은 적이 없다
    SW_EXPECT_FALSE( manager.isBusy() );

    SW_REQUIRE_TRUE( manager.beginCover( makeEffect( 1.0 ) ).has_value() );
    SW_EXPECT_FALSE( manager.beginCover( makeEffect( 1.0 ) ).has_value() );
    manager.update( 1.0f );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::HoldBlack );
    manager.fadeInFromBlack( makeEffect( 0.1 ) );
    manager.update( 5.0f );
    SW_EXPECT_NEAR( 1.0f, manager.getFade().getOverlayAlpha(), kTolerance );
    manager.reveal( makeEffect( 1.0 ) );
    manager.update( 0.25f );
    SW_EXPECT_NEAR( 0.75f, manager.getFade().getOverlayAlpha(), kTolerance );

    SW_REQUIRE_TRUE( manager.beginCover( makeEffect( 1.0 ) ).has_value() ); // 드러내는 중에는 받는다
    manager.reveal( makeEffect( 1.0 ) );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::FadingOut );
    manager.update( 1.0f );
    SW_EXPECT_TRUE( manager.getPhase() == FadePhase::FadingIn );
}

/** @brief [ScreenTransitionTest] 효과의 종류 · 색은 지금 구간의 것을 내주고, 곡선은 덮은 비율을 굽힌다 */
SW_TEST_CASE( ScreenTransitionTest, EffectTypeColorAndCurve )
{
    ScreenEffectDef wipeEffect = makeEffect( 1.0 );
    wipeEffect._type           = ScreenEffectType::Wipe;
    wipeEffect._color          = float4{ 1.0f, 0.5f, 0.0f, 1.0f };
    wipeEffect._curve          = BlendCurve::CubicIn;
    ScreenTransitionSubsystem::Fade fade;
    fade.beginFadeOut( wipeEffect );
    fade.update( 0.5f );
    SW_EXPECT_TRUE( fade.getEffect()._type == ScreenEffectType::Wipe );
    SW_EXPECT_TRUE( fade.getEffect()._color == wipeEffect._color );
    SW_EXPECT_NEAR( 0.125f, fade.getOverlayAlpha(), kTolerance );
    fade.update( 0.5f );
    SW_EXPECT_NEAR( 1.0f, fade.getOverlayAlpha(), kTolerance );
    fade.beginFadeIn( makeEffect( 1.0 ) );
    SW_EXPECT_TRUE( fade.getEffect()._type == ScreenEffectType::Fade );
}

/**
 * @brief [ScreenTransitionTest] 결정적 실행(프레임 고정 시간)에서는 페이드가 걷히는 프레임 수가 벽시계 · 시간 배율과 무관하게 같다
 * @details 시나리오 사진과 `<WaitRenderStable/>` 은 덮개(ScreenTransitionSubsystem::Fade)가 걷힐 때까지 시계를 붙잡는다. 페이드가 벽시계로 걷히면 붙잡은 프레임 수가 기계 속도에 따라 달라진다.
 *          페이드는 실제 경과로 돌아 정지(배율 0)에도 걷히고, 그 실제 경과는 고정 프레임 시간을 따른다(언리얼 `FApp::UseFixedTimeStep` 이 `FApp::GetDeltaTime` 을 고정하는 자리).
 */
SW_TEST_CASE( ScreenTransitionTest, FixedFrameDeltaFadeInTakesTheSameFrameCount )
{
    const uint32 frameCount = countFadeInFrames( 0.0166667f, 1.0f, 5 );
    SW_EXPECT_EQUAL( 21u, frameCount );                                       // 0.35 / 0.0166667 = 20.99…, 21 번째 프레임에 걷힌다
    SW_EXPECT_EQUAL( frameCount, countFadeInFrames( 0.0166667f, 1.0f, 40 ) ); // 느린 기계
    SW_EXPECT_EQUAL( frameCount, countFadeInFrames( 0.0166667f, 0.0f, 5 ) );  // 정지 메뉴(배율 0)
    SW_EXPECT_TRUE_MSG( countFadeInFrames( 0.0f, 1.0f, 40 ) != frameCount, "벽시계 실행인데 프레임 수가 같다 — 이 테스트가 벽시계 차이를 보지 못한다" );
}

SW_TEST_FILE_END()
