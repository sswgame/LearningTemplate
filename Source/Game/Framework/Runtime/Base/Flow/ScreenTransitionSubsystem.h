/**
 * @file ScreenTransitionSubsystem.h
 * @brief 화면을 덮고 드러내는 효과와 씬 전환 시퀀스(FadeOut → OnExecute → FadeIn) FSM 관리자입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Base/Flow/ScreenEffectDef.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) ScreenTransitionSubsystem::Fade: 화면을 덮는 비율 보간 서비스
    // ------------------------------------------------------------------------------
    /** @brief 화면을 덮고 드러내는 단계입니다. 화면 전환(`ScreenTransitionSubsystem`)의 단계이기도 하다 — 덮고, 덮인 동안 액션을 부르고, 드러낸다. */
    ENUM()
    enum class FadePhase : uint8
    {
        Idle = 0,
        FadingOut,
        HoldBlack,
        FadingIn,
    };

    // ------------------------------------------------------------------------------
    // 2) ScreenTransitionSubsystem: 화면 효과와 결합된 범용 화면 전환 관리자
    // ------------------------------------------------------------------------------
    /** @brief 화면 효과와 연동해 씬 전환 시퀀스(FadeOut → Execute → FadeIn)를 한곳에서 관리합니다. */
    REFLECT()
    class SW_GAME_API ScreenTransitionSubsystem final : public GameInstanceSubsystem
    {
    public:
        /** @brief 화면을 덮는 비율을 효과(`ScreenEffectDef`)의 길이 · 곡선으로 갱신합니다. */
        class SW_GAME_API Fade
        {
        public:
            /** @brief Idle · 덮은 비율 0 으로 시작합니다. */
            Fade();

            /** @brief 덮기를 시작합니다. 지금 덮은 비율에서 잇고, 남은 만큼만 걸립니다. */
            void beginFadeOut( const ScreenEffectDef& effect );
            /** @brief 다 덮인 화면에서 드러내기를 시작합니다. */
            void beginFadeIn( const ScreenEffectDef& effect );
            /** @brief 덮은 비율과 페이즈를 갱신합니다. */
            void update( float32 deltaTime );

            /** @brief 페이드가 진행 중인지 반환합니다. */
            bool isBusy() const { return _phase != FadePhase::Idle; }
            /** @brief 현재 페이드 페이즈를 반환합니다. */
            FadePhase getPhase() const { return _phase; }
            /** @brief 화면을 덮은 비율을 반환합니다(0 = 없음, 1 = 다 덮임). `Fade` 는 불투명도이고 `Wipe` 는 덮은 너비다. */
            float32 getOverlayAlpha() const { return _alpha; }
            /** @brief 지금 구간이 쓰는 효과입니다(종류와 색을 그리는 쪽이 읽는다). */
            const ScreenEffectDef& getEffect() const { return _effect; }

        private:
            /** @brief 효과와 시작 비율로 구간 하나를 시작합니다. */
            void beginPhase( FadePhase phase, const ScreenEffectDef& effect, float32 seconds, float32 startAlpha );

        private:
            ScreenEffectDef _effect;
            float32         _seconds; ///< 현재 구간 길이(초, 0 보다 크다)
            float32         _elapsed;
            float32         _startAlpha; ///< 구간을 시작할 때 덮은 비율
            float32         _alpha;      ///< 0=없음, 1=다 덮임
            FadePhase       _phase;
        };

        REFLECT_BODY();

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 화면 전환
        SW_SUBSYSTEM_NAME( "ScreenTransitionSubsystem", MemoryTag::Game );
        /** @brief 게임 인스턴스가 내려갈 때 전환 상태를 지웁니다. */
        void shutdownSubsystem() override { reset(); }

        /** @brief 초기 상태로 만듭니다. */
        ScreenTransitionSubsystem();

        /**
         * @brief 범용 전환 시퀀스(덮기 → onExecute 콜백 실행 → 드러내기)를 시작합니다.
         * @details 덮는 중(`FadePhase::FadingOut`)이면 `AlreadyExists` 로 거절한다 — 받으면 아직 안 부른 앞 액션을 덮어 잃는다(언리얼 `SeamlessTravel` 도 진행 중 새 이동을 거절한다).
         *          액션 안(`FadePhase::HoldBlack`, "다음 맵이 또 전환을 건다")과 드러내는 중에는 받는다 — 앞 액션은 이미 불렸다.
         */
        [[nodiscard]] expected<void> beginTransition( Delegate<void()> onExecute, const ScreenEffectDef& coverEffect = ScreenEffectDef{}, const ScreenEffectDef& revealEffect = ScreenEffectDef{} );
        /**
         * @brief 화면을 덮고 `reveal` 을 부를 때까지 덮은 채로 둡니다. 거절하는 때는 `beginTransition` 과 같습니다.
         * @details 덮인 동안의 일이 몇 프레임에 걸치는 쪽(월드 전환)이 쓴다. 다 덮였는지는 `getPhase() == FadePhase::HoldBlack` 이다.
         */
        [[nodiscard]] expected<void> beginCover( const ScreenEffectDef& effect );
        /** @brief `beginCover` 로 덮은 화면을 드러냅니다. 아직 덮는 중이면 다 덮인 뒤에 드러내고, 덮은 적이 없으면 아무것도 하지 않습니다. */
        void reveal( const ScreenEffectDef& effect );

        /** @brief 전환 FSM 과 덮은 비율을 갱신합니다. */
        void update( float32 deltaTime );

        /** @brief 전환 또는 페이드가 진행 중인지 반환합니다. */
        bool isBusy() const { return _phase != FadePhase::Idle || _fade.isBusy(); }
        /** @brief 현재 전환 단계를 반환합니다. */
        FadePhase getPhase() const { return _phase; }
        /**
         * @brief 전환 밖에서(로딩 화면이 닫혔다) 덮인 화면에서 드러냅니다. 전환이 덮는 중이거나 덮은 채로 있으면 아무것도 하지 않습니다 — 그 전환이 스스로 드러낸다.
         * @details 페이드를 직접 드러내면 덮기가 끝나지 않아 전환의 액션이 영영 불리지 않고 다음 전환도 모두 거절된다 — 그래서 고치는 페이드를 내주지 않는다.
         */
        void fadeInFromBlack( const ScreenEffectDef& effect );
        /** @brief 페이드 서비스를 반환합니다(읽기 전용). */
        const Fade& getFade() const { return _fade; }

    private:
        /** @brief 전환 상태를 초기화합니다. */
        FUNCTION( TestCallable )
        void reset();

    private:
        Fade                      _fade;
        Delegate<void()>          _pendingAction;
        optional<ScreenEffectDef> _revealEffect; ///< 다 덮인 뒤 드러낼 효과. 비면 `reveal` 이 올 때까지 덮은 채로 있다
        FadePhase                 _phase;
        [[maybe_unused]] uint8    _arrReserved[7];
    };
} // namespace sw
