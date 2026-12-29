/**
 * @file FrameClock.h
 * @brief 프레임 시계입니다 — 지난 실제 시간을 재고, 가변 델타 상한 · 시간 배율 · 고정 스텝 분할(프레임 시간 정책)을 한 곳에서 정합니다(언리얼 `FApp::DeltaTime` · `FixedDeltaTime`, 유니티 `Time.deltaTime` · `maximumDeltaTime`).
 *
 * @details 루프 본문에 흩어져 있던 시간 값(최대 델타 · 고정 스텝 길이 · 누산기)을 한 타입으로 모읍니다. 상용 엔진이 이 값들을
 *          설정으로 노출하는 이유는 두 가지입니다. 프로젝트마다 시뮬레이션 주기가 다르고, 고정 스텝에는 프레임당 상한이
 *          반드시 필요하기 때문입니다. 상한이 없으면 느린 프레임이 더 많은 스텝을 부르고, 그래서 더 느려지는 악순환(고정 스텝
 *          스파이럴)에 빠져 영원히 따라잡지 못합니다.
 *          기본값은 Core 가 정하지 않습니다. 값을 가진 쪽(엔진의 `EngineConfig`)이 만들 때 넘기고, `configure` 에 0 이하 값을 주면 모든 구성에서 치명 오류로 멈춘다(폴백하지 않는다, 범위는 설정 로드가 먼저 본다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimeSeconds.h"

namespace sw
{
    /** @brief 프레임을 이어 돌지입니다. 배속 프레임의 앞 걸음이 씬 진행까지 끝난 뒤(`FrameClock::runPendingSteps`)와 프레임 단계 하나가 끝난 뒤(`FrameStep`)에 정합니다. */
    enum class GameStepFlow : uint8
    {
        Continue, ///< 남은 걸음 · 단계를 이어 돈다
        EndFrame, ///< 남은 걸음 · 단계를 버리고 이 프레임을 닫는다 — 방금 돈 것이 이 프레임의 마지막이다
    };

    /**
     * @class FrameClock
     * @brief 실시간 경과를 가변 델타와 고정 스텝 수로 나눕니다.
     */
    class SW_API FrameClock
    {
    public:
        /**
         * @brief 게임 걸음 하나의 시간 분해 결과입니다. 한 프레임은 걸음 하나이고, 배속이 1 을 넘으면 1 배속 크기의 걸음 여러 개다(`FrameClock::nextStep`).
         * @details 배속을 델타에 곱하면 가변 틱이 N 배 걸음을 밟고 고정 스텝이 프레임 상한에서 버려져 1 배속과 다른 결과가 난다(감사 K-6).
         */
        struct Time
        {
            /** @brief 이번 걸음의 가변 델타입니다. 배율 1 이하는 실제 경과 × 배율, 1 초과는 실제 경과 그대로다. */
            GameSeconds _deltaTime;
            /** @brief 고정 스텝 하나의 길이입니다. */
            StepSeconds _fixedDeltaTime;
            /** @brief 최대 델타로 자른 이번 프레임의 실제 경과 — 시간 배율 · 정지를 곱하지 않은 값입니다(UI · 화면 전환). 첫 걸음에만 있고 그 뒤 걸음은 0 이다. */
            RealSeconds _unscaledDeltaTime;
            /** @brief 이번 걸음에 돌려야 하는 고정 스텝 수입니다. 상한에서 잘립니다. */
            uint32 _fixedStepCount;

            Time()
                : _deltaTime{}
                , _fixedDeltaTime{}
                , _unscaledDeltaTime{}
                , _fixedStepCount{ 0 }
            {
            }
        };

        /** @brief 시간 정책 값 넷입니다(최대 델타 · 고정 스텝 길이 · 걸음당 고정 스텝 상한 · 프레임당 게임 걸음 상한). */
        struct Params
        {
            float32 _maxFrameDeltaTime{ 0.0f };
            float32 _fixedDeltaTime{ 0.0f };
            uint32  _maxFixedStepPerFrame{ 0 };
            uint32  _maxGameStepPerFrame{ 0 }; ///< 벽시계 실행에서 배속이 한 프레임에 내는 걸음 상한. 고정 프레임 시간(결정적 실행)은 자르지 않는다
        };

        /** @brief 정책 없이 만듭니다. 설정을 읽은 뒤 `configure` 하기 전에는 `start` · `advance` 할 수 없습니다(값의 출처는 설정 파일 하나). */
        FrameClock();
        /** @brief @p params 를 정책으로 두고 만듭니다. 값은 모두 0 보다 커야 합니다. */
        explicit FrameClock( const Params& params );
        /** @brief @p params 를 정책으로 두고 @p clock 으로 경과를 잽니다(테스트는 `ManualClock` 을 밀어 잠들지 않는다). 시계는 빌려 쓰므로 이 객체보다 오래 살아야 합니다. */
        FrameClock( const Params& params, ClockReference clock );

        /** @brief 시간 정책을 설정합니다. 값은 모두 0 보다 커야 하고 아니면 멈춥니다(설정 로드가 `Min` 으로 이미 본다, 여기서 다른 값으로 바꾸지 않는다). */
        void configure( const Params& params );
        /** @brief 타이머와 누산기를 0 에서 다시 시작합니다. 루프 진입 직전에 한 번 부릅니다. */
        void start();

        /**
         * @brief 한 프레임을 진행하고 첫 게임 걸음을 반환합니다. 남은 걸음은 `hasPendingStep` · `nextStep` 으로 받습니다.
         * @param timeScale            게임 시간 배율(`GameTimeScaleSubsystem`). 1 초과면 걸음 수가 늘고(소수 몫은 다음 프레임으로 쌓는다) 걸음 크기는 그대로,
         *                             1 이하면 걸음 하나의 크기가 줄고, 0 이면 시간이 멈춥니다.
         * @param overrideFrameTime 0 보다 크면 벽시계 대신 이 시간을 이번 프레임의 경과로 씁니다(`-gv_fixedFrameDelta` — 결정적 실행).
         */
        Time advance( float32 timeScale = 1.0f, RealSeconds overrideFrameTime = RealSeconds{} );
        /** @brief 이번 프레임의 걸음이 상한(`_maxGameStepPerFrame`)에 잘렸으면 true 입니다(벽시계 실행). */
        bool isStepCapped() const { return _bStepCapped != SW_FALSE; }
        /**
         * @brief 이번 프레임의 남은 게임 걸음을 @p host 로 돌리고 마지막 걸음(렌더 제출에 넘길 것)을 돌려줍니다.
         * @details 앞 걸음의 씬 진행(`advanceGameStep`) → 결정적 시계(`advanceStepClock`) → 다음 걸음 → 게임 갱신(`updateGameStep`) 순서이고, 종료 요청이 들면 멈춥니다.
         *          THost 는 `bool isQuitRequested()` · `GameStepFlow advanceGameStep( GameSeconds )` · `void advanceStepClock()` · `float32 getTimeScale()` ·
         *          `void updateGameStep( const Time& )` 를 가집니다.
         * @return 호스트가 앞 걸음 뒤에서 프레임을 닫았으면(`GameStepFlow::EndFrame`) 비어 있습니다 — 돈 걸음은 씬 진행까지 끝났고 남은 걸음은 버렸다. 부른 쪽은 씬을 다시 진행하지 않는다.
         */
        template <typename THost>
        [[nodiscard]] optional<Time> runPendingSteps( Time step, THost& host )
        {
            while ( hasPendingStep() && host.isQuitRequested() == false )
            {
                if ( host.advanceGameStep( step._deltaTime ) == GameStepFlow::EndFrame )
                {
                    _pendingStepCount = 0;
                    return nullopt;
                }
                host.advanceStepClock();
                step = nextStep( host.getTimeScale() ); // 걸음 안에서 배속을 바꾸면(정지 등) 여기서 끝난다
                host.updateGameStep( step );
            }
            return step;
        }

    private:
        friend struct FrameClockTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 게임 시간 @p deltaTime 짜리 걸음을 만들고 고정 스텝 수를 셉니다. */
        Time makeStep( GameSeconds deltaTime );
        /** @brief 정책을 받았으면 true 입니다. */
        bool isConfigured() const { return _params._fixedDeltaTime > 0.0f; }
        /** @brief 이번 프레임에 걸음이 더 남았으면 true 입니다. */
        bool hasPendingStep() const { return _pendingStepCount > 0; }
        /**
         * @brief 다음 게임 걸음입니다(`hasPendingStep` 일 때만 부릅니다).
         * @param timeScale 지금 배율. `advance` 때와 다르면(걸음 도중 정지 · 감속 · 배속 변경) 남은 걸음을 버리고 이 걸음이 마지막이다 —
         *                  1 배속에서 그 변경이 다음 프레임부터 드는 것과 같다.
         */
        Time nextStep( float32 timeScale );

    private:
        ClockReference       _clock;        ///< 실제 시간을 읽는 시계
        MonotonicNanoseconds _previousTime; ///< 직전 `start` · `advance` 의 시각
        Params               _params;
        /** @brief 고정 스텝 누적기입니다. 한 걸음에 받는 시간 상한은 스텝 길이 × 걸음당 고정 스텝 상한이다. */
        FixedStepTimer _stepTimer;
        /** @brief 배속의 걸음 누적기입니다(스텝 1 = 게임 걸음 하나). 2.5 배속은 2 · 3 걸음이 번갈아 나온다. */
        FixedStepTimer _gameStepTimer;
        RealSeconds    _frameDelta;       ///< 이번 프레임의 실제 경과(최대 델타로 자른 값)
        float32        _frameScale;       ///< 이번 프레임을 연 배율
        uint32         _pendingStepCount; ///< `nextStep` 이 낼 남은 걸음 수
        uint8          _bStepCapped;      ///< 이번 프레임의 걸음이 상한에 잘렸다
    };
} // namespace sw
