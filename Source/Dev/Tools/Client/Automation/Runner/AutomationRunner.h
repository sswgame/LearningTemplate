/**
 * @file AutomationRunner.h
 * @brief 자동화 시나리오 실행기를 정의합니다. 입력 단계는 가상 입력으로, 단언과 환경 단계는 씬 틱 뒤에 프레임마다 진행하고 결과를 종료 코드로 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Task/TaskFuture.h"
#include "Core/Time/FrameTimestep.h"

#include "Dev/Tools/Automation/AutomationFrameStats.h"
#include "Dev/Tools/Automation/AutomationStallDetector.h"
#include "Dev/Tools/Automation/Interface/AutomationResult.h"
#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/IAutomationStepContext.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationEvaluator.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationHangWatchdog.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationReportParams.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunPolicy.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationRunTitleTracker.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationTimeline.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"
#include "Engine/Rendering/Graphics/View/ScreenshotRequestQueueSubsystem.h"

namespace sw
{
    class BusyTimeAccumulator;
    /**
     * @class AutomationStepTimeline
     * @brief 실행기가 "지금 몇 번째 프레임 · 단계이고 무엇을 기다리는가" 를 적어 두는 칸입니다. 판정(`AutomationEvaluator`)은 이 값을 직접 읽지 않고 단계 문맥으로만 받는다.
     * @details 벽시계가 프레임 종류별로 어디에 쓰였는지 모으는 `AutomationTimeline`(보고의 `timeline`)과 다르다 — 그쪽은 잰 값의 합계이고 이쪽은 진행 상태다.
     *          멤버는 게임 스레드가 `AutomationRunner` 와 엔진 단계(`AutomationRunnerSteps.cpp`)에서 직접 읽고 쓴다(진행 상태라 소유자는 하나, 접근 규칙이 따로 없다).
     *          상용 엔진 비교: 언리얼 `FAutomationTestBase` 의 `LatentCommands` 대기열이 프레임 · 대기 상태를 한 곳에 두는 것과 같다.
     */
    class SW_DEV_TOOLS_API AutomationStepTimeline
    {
    public:
        vector<PacketScreenshotRequest> _listPendingScreenshot; ///< 아직 렌더 패킷에 싣지 않은 스크린샷입니다.
        string                          _currentStepType;       ///< 마지막으로 시작한 실행 단계(입력 단계는 제외)
        string                          _clockHolderName;       ///< 시계를 붙잡은 조건의 이름(로그)
        string                          _waitingFor;            ///< 지금 붙잡은 단계가 기다리는 것(`waitUntilReady` 의 까닭). 놓이면 비운다
        optional<MonotonicNanoseconds>  _exitDeadline;          ///< `ExpectExitWithin` 이 정한 벽시계 시한(단조 시각)입니다. 비어 있으면 기다리지 않습니다.
        int32                           _expectedExitCode;      ///< `ExpectExitWithin exitCode` — 엔진이 끝낼 때 요청했어야 할 종료 코드입니다(`QuitRequestSubsystem`, 창 닫기는 0)
        MonotonicNanoseconds            _wallStart;             ///< 시나리오를 읽기 시작한 단조 시각(벽시계 감시의 기준)
        const BusyTimeAccumulator*      _pCompileBusy;          ///< 셰이더 공급자의 바쁜 시간(`ShaderCacheSubsystem::getCompileBusyTimeAccumulator`: 셰이더 로드 · PSO 생성). 그 시간은 벽시계 시한에 세지 않는다. 시작(`markWallStart`) 전에는 nullptr
        Duration                        _compileBusyAtStart;    ///< 시작 때 `_pCompileBusy` 의 값
        optional<MonotonicNanoseconds>  _wallEnd;               ///< 끝맺은 단조 시각(끝나기 전에는 비어 있다)
        MonotonicNanoseconds            _lastFrameEnd;          ///< 앞 프레임의 `onFrameEnd` 가 닿은 단조 시각(프레임 시간을 더하는 기준, 처음엔 `_wallStart`)
        MonotonicNanoseconds            _clockHoldStart;        ///< 시계 잡기가 시작된 컴파일을 뺀 시각(`readNowWithoutCompile`)
        size_t                          _nextStepIndex;         ///< 다음에 돌 단계의 순번
        uint32                          _frameIndex;            ///< 지금 시나리오 프레임(시작 전이면 0) — 단계 시점과 시한(`timeoutFrames`)의 축. 단계가 시계를 붙잡는 동안은 서 있다
        uint32                          _currentStepNumber;     ///< `_currentStepType` 의 파일 순번
        uint32                          _waitFrameCount;        ///< 시작 조건을 기다린 프레임 수입니다.
        uint32                          _screenshotRequestedCount;
        uint32                          _screenshotCompletedCount;
        uint8                           _bFinishWaiting      : 1; ///< 이 프레임에 `<Pass/>` 가 뒤의 일을 기다린다 - 시나리오 시한에 세지 않는다(그 대기는 `kMaxFinishWaitFrames` 가 따로 묶는다)
        uint8                           _bClockHeld          : 1; ///< 이 프레임을 시계 잡기 조건이 붙잡았다(`onFrameBegin` 이 정하고 `onFrameEnd` 가 단계를 건너뛴다)
        uint8                           _bSimulationOnlyWait : 1; ///< 붙잡은 `WaitUntil` 이 그리지 않는 프레임으로 기다린다(`AutomationRunner::canWaitWithoutDrawing`). 놓거나 포기하면 지운다
        uint8                           _bDrawnProbe         : 1; ///< 그리지 않고 시한에 닿은 `WaitUntil` 이 한 프레임을 그려 감시 값을 다시 읽는 중이다(`startDrawnProbe`)
        [[maybe_unused]] uint8          _reserved            : 4;
        uint32                          _assetStableFrameCount; ///< `<Screenshot>` 앞에서 에셋 일이 0 인 채로 지난 프레임 수입니다
        /// `<Screenshot stability="Render">` 의 렌더 정착(에셋 일 + 정착 조건)이 선 때의 `_holdFrameCount`(서지 않았으면 `kNotStable`) — 그다음 프레임부터 화면 덮개 · 뒤 프레임을 센다
        uint32                  _stableHoldFrame;
        uint32                  _holdFrameCount;           ///< 지금 단계(`<WaitUntil>` · 마크를 기다리는 에디터 입력)가 시나리오 시계를 붙잡은 프레임(그동안 `_frameIndex` 는 그대로다)
        AutomationStallDetector _stabilityStallClock;      ///< 렌더 정착 조건의 진척이 그대로인 그린 프레임 수(`Config/Dev/DevConfig.json:_scenarioRun` 의 `_stallFrames` 와 견준다)
        uint64                  _stabilityPresentedFrames; ///< 정지 시한을 마지막으로 센 때의 그린 프레임 수(`RenderPresentCounter`) — 그리지 않은 프레임은 세지 않는다
        /// 렌더 정착 대기가 뷰 기록을 새로 시작했으면, 새 기록의 첫 프레임까지 그렸을 때의 그린 프레임 수(`RenderPresentCounter`)입니다. 이 대기에서 아직 새로 시작하지 않았으면 비어 있다
        optional<uint64>                 _historyRestartPresentedFrames;
        unique_ptr<IAutomationStepState> _pHeldStepState;         ///< 붙잡은 단계가 맡긴 상태(`setHeldStepState`). 그 단계가 놓이면 지운다
        const AutomationStep*            _pHeldStateStep;         ///< `_pHeldStepState` 를 맡긴 단계(없으면 nullptr)
        unique_ptr<IAutomationStepState> _pRetiredStepState;      ///< 걷은 상태(`clearHeldStepState`)가 대기 함수가 돌아올 때까지 사는 칸. `AutomationRunner::onFrameEnd` 가 대기 함수 뒤에 비운다
        MonotonicNanoseconds             _holdStart;              ///< 지금 단계가 붙잡기 시작한 컴파일을 뺀 시각(`readNowWithoutCompile`, `<WaitUntil timeoutWall>` 의 시한 기준)
        AutomationStallWatchdog          _wallStallClock;         ///< `<WaitUntil timeoutWall>` 가 기다리는 벽시계 감시 값의 활동 수가 그대로인 초(`Config/Dev/DevConfig.json:_scenarioRun` 의 `_stallWall` 와 견준다)
        uint32                           _clockHoldFrameCount;    ///< 시계 잡기 조건이 이어서 붙잡은 프레임
        uint32                           _seenFrameCount;         ///< `onFrameEnd` 가 불린 횟수(붙잡힌 프레임도 센다 — 크래시 자리를 갱신하는 박자)
        optional<MonotonicNanoseconds>   _waitReported;           ///< 지금 대기를 마지막으로 로그에 찍은 시각(아직 찍지 않았으면 비어 있다, `reportOngoingWait`)
        string                           _noDrawStartValue;       ///< 그리지 않고 기다리기 시작할 때의 감시 값 글(`finishDrawnProbe` 가 그동안 바뀌는 값을 가린다)
        string                           _drawnProbeValue;        ///< 그려 보기 전 감시 값의 글(`startDrawnProbe`)
        uint32                           _drawnProbeHeldFrames;   ///< 그려 보기 전까지 붙잡은 프레임 수(실패 줄에 적는다)
        uint32                           _packedAdvanceFrames;    ///< 지금 `<AdvanceSimulation>` 구간에서 걸음을 묶어 흘릴 남은 시나리오 프레임(이번 프레임 포함. 구간 밖 · 그리는 끝 프레임이면 0)
        uint32                           _advanceDrawnFramesLeft; ///< 그 구간에서 앞으로 더 그릴 호스트 프레임 수. 0 이면 그리지 않는다(재지 않는 부하 실행의 `render="true"` 만 0 이 아니다)
        /// 붙잡은 `WaitUntil` 의 호스트 프레임에 게임 걸음을 묶어도 될 때 그 프레임 시한입니다(그리지 않고 기다리는 `Simulation` 값이나 그리며 기다리는 게임 시계 값 + 프레임 · 게임 초 시한). 그 밖의 대기는 비어 있고, 놓거나 포기하면 지운다
        optional<uint32> _heldStepTimeoutFrames;
        uint32           _plannedStepCount; ///< 이 호스트 프레임에 실행기가 건 게임 걸음 수(1 = 배속 없음 — `planGameSteps`)
        uint32           _packedStepCount;  ///< 배속으로 호스트 프레임 없이 돈 게임 걸음 수의 합(끝 줄 `Automation.TimeScaleSteps`)
        /** @brief `_stableHoldFrame` 의 "아직 서지 않았다" 입니다. */
        static constexpr uint32 kNotStable = 0xFFFFFFFFu;

        AutomationStepTimeline();

        /** @brief 사진 정착의 단계 상태(`_assetStableFrameCount` · `_stableHoldFrame` · 정지 시계 · 뷰 기록 새로 시작)를 지웁니다 — 사진 단계가 놓이거나 포기했다. */
        void clearScreenshotStability()
        {
            _assetStableFrameCount = 0;
            _stableHoldFrame       = kNotStable;
            _stabilityStallClock.reset();
            _historyRestartPresentedFrames.reset();
        }
        /** @brief 스크린샷을 대기열에 더합니다(`<Screenshot>`). 렌더 패킷이 한 장씩 꺼내 간다. */
        void requestScreenshot( PacketScreenshotRequest request );
        /**
         * @brief 붙잡은 단계가 맡긴 상태를 걷습니다(그 단계가 놓였거나 포기했거나 실행이 끝났다).
         * @details 상태는 바로 지우지 않고 `_pRetiredStepState` 로 옮겨 대기 함수가 돌아올 때(`AutomationRunner::onFrameEnd`)까지 둔다 — 대기 함수가 `waitUntilReady` · `giveUpWait`
         *          뒤에도 `AutomationHeldProperties::read` 가 돌려준 참조를 쓸 수 있다.
         */
        void clearHeldStepState()
        {
            if ( _pHeldStepState != nullptr ) // 한 대기 함수 안에서 두 번 걷어도(놓기 뒤 포기) 먼저 걷은 상태를 지우지 않는다
                _pRetiredStepState = std::move( _pHeldStepState );
            _pHeldStateStep = nullptr;
            _waitingFor.clear();
            _wallStallClock.reset();
            _heldStepTimeoutFrames.reset();
        }
        /** @brief 그리지 않는 진행 구간을 엽니다(@p frameCount 는 그리는 끝 프레임을 뺀 수). */
        void openSkippedAdvanceSpan( uint32 frameCount )
        {
            _packedAdvanceFrames    = frameCount;
            _advanceDrawnFramesLeft = 0;
        }
        /**
         * @brief 부하 시나리오의 모두 그리는 진행(`render="true"`, @p frameCount 프레임)을 만난 프레임에 부릅니다.
         * @details 재지 않는 실행(@p bLoadMeasured 거짓)은 걸음을 묶는 구간으로 열고 앞 @p drawnFrameLimit 호스트 프레임만 그립니다. 이 실행이 보는 것은 그린 프레임의 결함
         *          (검증 층 · 교착 · bindless)이라 몇 프레임은 남긴다. 시나리오 프레임 수는 같습니다. 재는 실행은 아무것도 하지 않아 모든 프레임이 보통 프레임입니다.
         */
        void openRenderedAdvanceSpan( uint32 frameCount, bool bLoadMeasured, uint32 drawnFrameLimit )
        {
            if ( bLoadMeasured )
                return;
            _packedAdvanceFrames    = frameCount;
            _advanceDrawnFramesLeft = drawnFrameLimit;
        }
        /** @brief 호스트 프레임 처음에 한 번 부릅니다. 진행 구간의 그리지 않는 프레임이면 true 이고, 그리는 프레임이면 남은 그릴 수를 하나 줄입니다. */
        [[nodiscard]] bool takeSkippedAdvanceFrame()
        {
            if ( _packedAdvanceFrames == 0 )
                return false;
            if ( _advanceDrawnFramesLeft == 0 )
                return true;
            --_advanceDrawnFramesLeft;
            return false;
        }
        /**
         * @brief 다음 호스트 프레임에 돌 게임 걸음 수입니다(1 = 배속 없음). 진행 구간과 걸음을 묶어도 되는 조건 대기(`_heldStepTimeoutFrames`)에만 1 을 넘습니다.
         * @details 진행 구간은 남은 프레임을 넘지 않는다(뒤 단계가 도는 프레임이 밀리지 않는다). 조건 대기는 시한을 걸음마다 세고, 그리지 않는 대기는 조건도 걸음마다 판정해(`recordGameStep`) 선 걸음에서
         *          프레임을 닫으므로 배율 그대로 건다. 유니티 플레이 모드 테스트가 `Time.timeScale` 을 올려 한 프레임에 `FixedUpdate` 를 여러 번 돌리는 자리다(걸음 크기는 그대로).
         * @param timeScale 실행의 배속(`gv_scenarioTimeScale`). 1 이하면 늘 1 입니다.
         */
        [[nodiscard]] uint32 planGameSteps( uint32 timeScale ) const
        {
            if ( timeScale <= 1 )
                return 1;
            if ( _holdFrameCount > 0 )
                return _heldStepTimeoutFrames.has_value() ? timeScale : 1u;
            if ( _packedAdvanceFrames <= 1 )
                return 1;
            return timeScale < _packedAdvanceFrames ? timeScale : _packedAdvanceFrames;
        }
        /**
         * @brief 실행기가 건 배속 프레임의 앞 걸음 하나가 씬 진행까지 끝났습니다. 1 배속이면 호스트 프레임 하나가 끝난 자리라, 그 걸음을 시나리오 프레임(진행 구간)이나 붙잡은 프레임(조건 대기)으로 셉니다.
         * @param bEndsFrame 이 걸음에서 프레임을 닫아야 하는지 — 붙잡은 `WaitUntil` 의 조건이 섰거나, 진행 구간의 걸음이 로딩 화면을 열어 다음 걸음부터 게임이 흐르지 않는다
         * @return 남은 걸음을 버리고 프레임을 닫아야 하면 `GameStepFlow::EndFrame` 입니다. 그 걸음은 세지 않는다 — 그 프레임의 `AutomationRunner::onFrameEnd` 가 1 배속의 같은 걸음과 같은 값으로 놓거나 포기하거나 센다.
         */
        [[nodiscard]] GameStepFlow recordGameStep( bool bEndsFrame )
        {
            if ( _holdFrameCount > 0 )
            {
                const bool bTimedOut = _heldStepTimeoutFrames.has_value() == false || _holdFrameCount >= *_heldStepTimeoutFrames;
                if ( bEndsFrame || bTimedOut )
                    return GameStepFlow::EndFrame;
                ++_holdFrameCount;
                ++_packedStepCount;
                return GameStepFlow::Continue;
            }
            // 이 걸음이 구간의 마지막 그리지 않는 프레임이면 닫는다. 계획(`planGameSteps`)은 넘기지 않지만, 넘긴 걸음이 뒤 단계의 프레임을 지나가게 두지 않는다.
            if ( bEndsFrame || _packedAdvanceFrames <= 1 )
                return GameStepFlow::EndFrame;
            ++_frameIndex;
            --_packedAdvanceFrames;
            ++_packedStepCount;
            return GameStepFlow::Continue;
        }
        /**
         * @brief 그리지 않는 프레임만으로 시한에 닿은 `WaitUntil` 의 감시 값 글 @p valueText 를 적고, 다음 프레임을 그리게 합니다(`_bSimulationOnlyWait` 를 지운다).
         * @details 실패 길에서만 부른다. 다음 프레임의 `finishDrawnProbe` 가 등록 오류인지 정한다.
         */
        void startDrawnProbe( string valueText, uint32 heldFrameCount )
        {
            _drawnProbeValue      = std::move( valueText );
            _drawnProbeHeldFrames = heldFrameCount;
            _bDrawnProbe          = SW_TRUE;
            _bSimulationOnlyWait  = SW_FALSE;
            _heldStepTimeoutFrames.reset(); // 그려 보는 프레임은 한 걸음이다
        }
        /**
         * @brief 그린 프레임 뒤의 판정입니다. 그리지 않는 동안 그대로였던 값이 그린 프레임에서 조건을 맞췄거나(@p bReadyAfterDraw) 바뀌었으면(@p valueTextAfter)
         *        `WatchSourceMismatch`, 아니면 `WaitTimeout` 입니다.
         * @details 그린 프레임에서만 바뀐 값은 렌더 스레드가 쓴다. `Simulation` 등록은 그리기 없이 시한을 다 써 버려 대기가 시한 탓으로 진다(5ac8a7ba12 `Log.Count`).
         *          그리지 않는 동안에도 바뀐 값(속도 · 자리)은 시뮬레이션이 쓰는 것이라 시한 실패다.
         */
        [[nodiscard]] AutomationFailureType finishDrawnProbe( bool bReadyAfterDraw, string_view valueTextAfter )
        {
            const bool bUnchanged     = _noDrawStartValue == _drawnProbeValue;
            const bool bChangedByDraw = bReadyAfterDraw || string_view{ _drawnProbeValue } != valueTextAfter;
            const bool bRenderWritten = bUnchanged && bChangedByDraw;
            _noDrawStartValue.clear();
            _drawnProbeValue.clear();
            _bDrawnProbe = SW_FALSE;
            return bRenderWritten ? AutomationFailureType::WatchSourceMismatch : AutomationFailureType::WaitTimeout;
        }
        /** @brief 아직 렌더 패킷에 싣지 않은 사진 하나를 꺼냅니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<PacketScreenshotRequest> takePendingScreenshot();
        /** @brief 요청했지만 아직 우편함(렌더 패킷)에 맡기지 않은 사진이 있으면 true 입니다 — 렌더 스레드가 다 썼는지는 `hasPendingScreenshot` 이 본다. */
        [[nodiscard]] bool hasQueuedScreenshot() const { return _listPendingScreenshot.empty() == false; }
        /** @brief 요청한 스크린샷이 아직 다 써지지 않았으면 true 입니다(대기열에 남았거나 렌더 스레드가 덜 썼다). */
        [[nodiscard]] bool hasPendingScreenshot() const { return hasQueuedScreenshot() || _screenshotCompletedCount < _screenshotRequestedCount; }
    };

    enum class AutomationStepReadiness : uint8;

    class GameObjectManager;
    class InputSubsystem;
    class Scene;
    struct SceneHandle;

    /**
     * @class AutomationRunner
     * @brief 시나리오 한 편을 프레임마다 진행합니다. `Engine` 가 `-scenario` 를 받으면 하나를 가지고 프레임 앞뒤에서 부릅니다.
     * @details 프레임 0 은 시작 조건이 처음 참인 프레임이다. 그때 단계를 검사하고(레지스트리와 감시 값은 모듈이 로드된 뒤라 그때 채워져 있다) 입력 단계를
     *          가상 입력 원천(`VirtualInputScript`)으로 옮겨 `InputSubsystem` 에 붙이므로, 입력 단계의 프레임 번호는 가상 입력 프레임 번호와 같다.
     *          단언과 환경 단계는 그 프레임의 씬 틱 뒤(`onFrameEnd`)에 돈다. 단언 실패는 적어 두고 계속 가며, 끝에서 `Failed` 가 된다.
     *          끝나면 가상 입력을 떼고 `[Scenario]` 요약 줄과 (요청됐으면) JSON 보고를 쓴다. 게임 스레드에서만 쓴다.
     *          판정(비교 · 실패 · 로그 게이트)은 `AutomationEvaluator`, 진행 상태(프레임 · 단계 순번 · 대기 · 시한)는 `AutomationStepTimeline` 이 값 멤버로, 보고 쓰기는 `AutomationReportParams::write` 가 맡는다 —
     *          실행기는 시작 · 프레임 · 끝맺음을 잇는 얇은 몸통이다.
     */
    class SW_DEV_TOOLS_API AutomationRunner final : public IAutomationStepContext
    {
    public:
        /** @param pLogPolicy 세션 수명의 로그 판정(`AutomationSessionSubsystem::getLogPolicy`) — 판정이 빌려 쓴다. */
        explicit AutomationRunner( shared_ptr<AutomationLogPolicy> pLogPolicy );
        ~AutomationRunner() override;

        AutomationRunner( const AutomationRunner& )            = delete;
        AutomationRunner& operator=( const AutomationRunner& ) = delete;

        /**
         * @brief 재현 명령(보고의 `reproduce`)의 재료를 정합니다 — 세션이 게임 · 백엔드 · 에디터 · 시나리오 목록을 채워 시작 전에 넘깁니다.
         * @details 시나리오 인자(`_scenarioArgument`)가 비어 있으면(세션 없이 돌리는 테스트) 보고의 `reproduce` 는 빈 글입니다. 이 시나리오의 `<Launch>` 선언 변수는 보고를 쓸 때 실행기가 더한다.
         */
        void setReproduceInput( AutomationReproduceInput input ) { _reproduceInput = std::move( input ); }
        /**
         * @brief 행 감시 스레드를 켭니다(시작 전에 부릅니다). 프레임이 멈춰 실행기가 끝맺지 못해도 상한 + 유예 뒤에 감시가 보고를 쓰고 종료 코드 12 로 프로세스를 끝냅니다.
         * @details 프로세스를 끝내므로 실제 `App` 실행을 구동하는 세션만 켠다. 손으로 실행기를 돌리는 테스트는 켜지 않는다.
         */
        void armHangWatchdog() { _bHangWatchArmed = SW_TRUE; }
        /**
         * @brief 지금 RHI 백엔드의 이름(`DirectX12` · `Vulkan` …, 창 있는 호스트의 `gv_rhiBackend`)입니다. 엔진 서비스가 없거나 창이 없으면(디바이스를 만들지 않은 호스트) 빈 글입니다.
         * @details 렌더러(`FrameRenderer`)는 이 층보다 위라 읽지 않는다 — 백엔드 교체가 `gv_rhiBackend` 를 갱신하므로 같은 값이다.
         */
        [[nodiscard]] static string findBackendName();

        /**
         * @brief 시나리오 파일(에셋 경로 또는 절대 경로)을 읽고 실행을 엽니다. 읽지 못하면 결과가 LoadError 이고 다음 `onFrameEnd` 에서 끝납니다.
         * @param loadRequest 부하 시나리오의 규모 · 프레임 수 · 재지 않고 돌리기(`AutomationLoadRequest`)
         * @details 이 구성에 없는 단계(Shipping 의 `DevCommand`)가 들었으면 결과는 Skipped 입니다.
         */
        void startFromPath( const AssetID& assetID, const AbsolutePath& reportPath, const AutomationLoadRequest& loadRequest = {} );

        /**
         * @brief 시작 조건을 보기 전에 @p scenePath 가 활성 씬이기를 기다립니다 — 게임이 기동하며 그 씬을 열고(`gv_firstScene`), 다른 씬이 서면 이것이 엽니다.
         * @details 열리기를 시작 시한(`startTimeoutFrames`) 안에서 기다리고, 못 열면 읽기 오류(11)다. `startFromPath` 뒤 첫 `onFrameBegin` 전에 부른다.
         */
        void requireStartScene( string_view scenePath );

        /** @brief 프레임 시작(입력 `beginFrame` 전)에 부릅니다. 시작 조건을 보고, 시작했으면 가상 입력을 붙이고 입력 전 단계(`_bBeforeInput`)를 돌립니다. */
        void onFrameBegin( InputSubsystem& input );
        /** @brief 프레임 끝(씬 틱과 렌더 제출 뒤)에 부릅니다. 이 프레임의 나머지 단계, 시간 초과, 끝을 확인합니다. 끝났으면 결과를, 아니면 Running 을 반환합니다. */
        AutomationResult onFrameEnd( InputSubsystem& input );
        /**
         * @brief 창이 닫혀 루프가 끝났습니다. `ExpectExitWithin` 을 기다리던 중이면 그 시한 안인지로, 아니면 "끝나기 전에 닫혔다" 로 끝냅니다.
         * @return 최종 결과(이미 끝났으면 그 결과)
         */
        AutomationResult onWindowClosed();

        /** @brief `<Screenshot>` 이 요청한 경로를 하나 다음 렌더 패킷에 넘깁니다(그 패킷이 그린 이미지가 찍힙니다). 패킷 하나에 사진 하나라 앞 것이 아직 실리지 않았으면 다음 프레임에 맡깁니다. */
        void forwardPendingScreenshot();
        /**
         * @brief 이번 프레임 끝 단계가 방금 제출한 패킷의 렌더 결과를 읽어야 하면 true 입니다 — 사진이 남았거나, 차례를 묻는 단계(대기 · 사진 · 렌더 정착)나 그린 값을 읽는 단계가 이 프레임에 돌 차례다.
         * @details 세션이 단계 앞에서 패킷을 비운다(`AutomationSessionSubsystem::onFrameEnd`). 비우지 않으면 렌더 스레드가 몇 패킷 뒤처졌는지(0 ~ 큐 깊이 − 1)에 따라 정착 조건이
         *          다른 프레임의 값을 읽는다 — 컷 직후에는 컷 전 정지 프레임 수를 읽어 바로 놓았고, 놓는 프레임이 실행마다 달라 사진의 TAA 누적 · 지터 위상이 갈렸다.
         */
        [[nodiscard]] bool needsRenderedFrame() const;
        /** @brief 렌더 스레드가 지금까지 쓴 시나리오 스크린샷 수입니다(Engine 가 `onFrameEnd` 전에 넘긴다). `<ExpectImage>` 는 이것이 오를 때까지 기다린다. */
        void setCompletedScreenshotCount( uint32 completedCount ) { _run._screenshotCompletedCount = completedCount; }

        // --- 단계 문맥(`IAutomationStepContext`): 단계 함수가 쓰는 좁은 면입니다 ---

        /** @brief 단계 처리기가 실패를 적습니다(시나리오는 계속 진행하고 끝에서 Failed 가 됩니다). */
        void recordFailure( const AutomationStep& step, string_view message ) override;
        /**
         * @brief 단계 차례 함수(`AutomationStepReadinessFunction`)가 기다리는 대상이 아직이면(@p bReady 가 false) 시나리오 시계를 한 프레임 붙잡습니다.
         * @details `WaitUntil` 과 같다 — 붙잡은 프레임은 세지 않고 뒤의 입력 이벤트를 한 프레임 민다. 준비되면 붙잡은 프레임 수를 로그로 남긴다.
         * @return 붙잡았으면 Hold, 준비됐거나 @p timeoutFrames 를 다 기다렸으면 Run 입니다(그 단계가 돌며 실패를 적는다).
         */
        AutomationStepReadiness waitUntilReady( const AutomationStep& step, InputSubsystem& input, bool bReady, uint32 timeoutFrames, string_view waitingFor ) override;
        /** @brief 붙잡은 프레임 수가 `kWaitingForRefreshFrames` 의 배수(처음 프레임 포함)이면 true 입니다(`IAutomationStepContext::isWaitingForDue`). */
        [[nodiscard]] bool isWaitingForDue() const override;
        /**
         * @brief `waitUntilReady` 의 벽시계판입니다. 붙잡기를 시작한 뒤 @p wallTimeout(`scaleWallTime` 배)이 지나면 놓습니다(`<WaitUntil timeoutWall>`).
         * @details 바깥 일(자식 프로세스 종료 · 파일 · GPU)은 게임 시간과 무관하다. 게임 초(`timeout`)로 기다리면 고정 델타로 프레임 수가 되어, 무인 실행처럼 프레임이
         *          빨리 돌면 20 초가 0.8 초가 되어 넷플레이 종료 대기가 졌다(editor.net_sync_objects).
         */
        AutomationStepReadiness waitUntilReadyWithin( const AutomationStep& step, InputSubsystem& input, bool bReady, Duration wallTimeout, string_view waitingFor ) override;
        /** @brief 활성 씬의 에셋 일이 0 이 될 때까지 붙잡습니다(`IAutomationStepContext::waitUntilAssetsReady`). 디더 끝내기 · 게임 시간 정지 · 정지 시한은 `Assets.Pending` 의 `<WaitUntil>` 과 같은 함수를 쓴다. */
        [[nodiscard]] AutomationStepReadiness waitUntilAssetsReady( const AutomationStep& step, InputSubsystem& input, Duration wallTimeout ) override;
        /** @brief @p scenario 의 `wallTimeout` 에 단계마다 그 종류의 벽시계 예산(`AutomationStepRegistration::_wallBudget`)을 더한 상한입니다. 실행기와 백엔드마다 실행의 부모가 같은 값을 쓴다. */
        [[nodiscard]] static Duration computeWallLimit( const AutomationScenario& scenario );
        /**
         * @brief 시나리오에 적은 벽시계 시간 @p wallTime 을 이 기계의 배율(`gv_scenarioWallScale`)로 늘린 값입니다. 벽시계 시한(전체 그물 · `WaitUntil timeoutWall` · 종료 시한)은 모두 이 값을 쓴다.
         * @details 벽시계 시한은 멈춘 실행을 잡는 안전 그물이고 통과는 조건이 정한다. 전체 그물만 늘리고 단계 시한을 그대로 두면 느린 기계(소프트웨어 렌더러)에서 옳게 늦은 실행이
         *          단계 시한에서 졌다 — 시간이 정답을 가른 자리다.
         */
        [[nodiscard]] static Duration scaleWallTime( Duration wallTime );
        /** @brief 붙잡은 단계 @p step 이 맡긴 상태입니다(다른 단계의 것이면 nullptr). */
        IAutomationStepState* findHeldStepState( const AutomationStep& step ) const override;
        /** @brief 붙잡은 단계 @p step 의 상태를 맡깁니다 — `waitUntilReady` 가 Run 을 돌려줄 때 · `endRun` 이 지운다. */
        IAutomationStepState& setHeldStepState( const AutomationStep& step, unique_ptr<IAutomationStepState> state ) override;
        /**
         * @brief 대기(`<WaitUntil>` · 사진 정착 · `<WaitRenderStable/>` · 에디터 입력 대상 · `<EditorWaitStable/>`)가 시한 · 정지 시한에 걸렸다 — 실패를 적고 시나리오를 끝냅니다(포기는 그 시나리오의 끝이다).
         * @details 실패만 적고 다음 단계로 가면 뒤의 대기가 모두 다시 시한까지 기다린다(사진마다 수천 프레임).
         * @param target 감시 값 · 조건 이름. 반복 실패 차단 열쇠 `<단계 종류> <target>` 의 꼬리다(`AutomationRunResult::withRepeatKey`).
         */
        void giveUpWait( const AutomationStep& step, AutomationFailureType type, string_view target, string_view reason ) override;
        void giveUpAfterFrames( const AutomationStep& step, AutomationFailureType type, string_view target, uint32 frameCount, string_view waitingFor ) override;
        /** @brief 단계가 시나리오를 끝냅니다. `Pass` · `Fail` · `Skip` 을 판정 값(통과 · 단언 실패 · 건너뜀)으로 번역해 `finish` 를 부릅니다. */
        void endScenario( AutomationStepEnd end, string_view reason ) override;
        /** @brief 워커가 낼 값의 상한 판정을 `<Pass/>` 로 미룹니다(`AutomationEvaluator::deferExpectAtMost`). */
        void deferExpectAtMost( const AutomationStep& step, string description, float64 limit, shared_ptr<const AutomationDeferredValue> pValue ) override
        {
            _evaluator.deferExpectAtMost( step, std::move( description ), limit, std::move( pValue ) );
        }
        void               restoreFileAtEnd( const AbsolutePath& absolutePath, string originalText ) override;
        [[nodiscard]] bool restoreFilesNow() override;
        /** @brief 상대 경로면 산출물 폴더 아래로 둡니다(단계 처리기가 파일을 쓸 때). */
        AbsolutePath resolveOutputPath( string_view file ) const override;
        /** @brief 지금 시나리오 프레임(시작 전이면 0)입니다. */
        uint32 getFrameIndex() const override { return _run._frameIndex; }
        /** @brief 게임 시간 길이를 시나리오 프레임 수로 바꿉니다(고정 프레임 시간으로 반올림). 단계의 `seconds` · `timeout` 속성이 씁니다. */
        uint32 convertToFrames( Duration gameTime ) const override;
        /** @brief 활성 씬의 오브젝트 매니저입니다(없으면 nullptr). */
        GameObjectManager*    findActiveObjectManager() const override;
        AutomationFrameStats& getFrameStats() override { return _frameStats; }
        /** @brief 측정 창을 엽니다(창 길이는 벽시계 상한 `computeWallLimit` 에 든다). `<BeginLoadWindow/>` 가 부릅니다. 재지 않는 실행(`_bCheckOnly`)은 연 것만 적습니다. */
        void startLoadWindow() override;
        /** @brief 입력 단계가 이벤트를 넣는 가상 입력 원천입니다. 다른 모듈의 입력 단계(액션 단계)도 준비 함수에서 씁니다. */
        VirtualInputScript& getInputScript() override { return _inputScript; }
        /** @brief 시나리오를 돌리는 입력 관리자입니다(시작 프레임부터, 그 전에는 nullptr). 액션 단계가 입력 맵의 바인딩을 읽습니다. */
        InputSubsystem* findInputManager() const override { return _pInputSubsystem; }

        /**
         * @brief 시나리오를 판정 @p runResult 로 바로 끝냅니다. 이미 끝났으면 무시합니다.
         * @details 통과로 끝맺었는데 실패가 적혀 있으면 첫 실패 줄(과 그 종류)이 까닭인 실패가 된다(`AutomationRunResult::concludeWithFailures`).
         */
        void finish( const AutomationRunResult& runResult );

        bool isActive() const { return _runResult.has_value() == false; }
        /** @brief 시작 조건을 지나 단계를 돌기 시작했으면 true 입니다. */
        bool hasStarted() const { return _bStarted == SW_TRUE; }
        /** @brief 마지막으로 시작한 실행 단계의 이름입니다(아직 없으면 빈 글). 창 제목과 단계 로그가 씁니다. */
        const string& getCurrentStepType() const { return _run._currentStepType; }
        /** @brief 그 단계가 파일에서 몇 번째인지(0 부터)입니다. */
        uint32 getCurrentStepNumber() const { return _run._currentStepNumber; }
        /**
         * @brief 끝맺음(요약 줄, 보고, 가상 입력 떼기)까지 마쳤는지 묻습니다.
         * @details `isActive` 가 false 여도 아직 끝맺지 않았을 수 있다. 시작 프레임(`onFrameBegin`)에서 읽기 오류나 시작 시한으로 끝나면
         *          그 프레임의 `onFrameEnd` 가 끝맺고 결과를 돌려준다. 루프는 이것으로 `onFrameEnd` 를 부를지 정한다.
         */
        bool             hasEnded() const { return _bEnded == SW_TRUE; }
        AutomationResult getResult() const { return _runResult.has_value() ? _runResult->getResult() : AutomationResult::Running; }
        /** @brief 끝난 판정입니다(도는 중이면 없다). 끝 줄 · 체인 · 보고 · HUD 가 이 값 하나를 찍는다. */
        const optional<AutomationRunResult>& getRunResult() const { return _runResult; }
        const AutomationScenario&            getScenario() const { return _scenario; }
        const vector<string>&                getFailures() const { return _evaluator.getFailures(); }
        /** @brief 로그 게이트가 처리하지 않았다고 본 줄입니다. 비어 있지 않으면 실패가 없어도 결과는 `UnhandledLog` 입니다. */
        const vector<string>& getUnhandledLogs() const { return _evaluator.getUnhandledLogs(); }
        /** @brief 지금까지 모은 Warning · Error 줄 수입니다(허용 판정 전 — 진행 표시용, 판정은 끝의 로그 게이트). */
        uint32 getCapturedWarningErrorCount() const { return _evaluator.getCapturedWarningErrorCount(); }

    private:
        /** @brief 엔진 단계(`AutomationRunnerSteps.cpp`, 레지스트리에 등록)는 가상 입력 원천 · 판정 · 진행 상태(스크린샷 대기열 · 종료 시한)를 직접 만진다. */
        friend struct AutomationRunnerEngineSteps;

        /**
         * @brief 활성 창을 전경으로 가져옵니다(시나리오 루트 속성 `requireForeground`). 이미 전경이면 아무것도 하지 않습니다.
         * @return 이 호출 뒤 창이 전경이면 true 입니다. 창이 없거나 이 세션이 전경을 줄 수 없으면(원격 · 잠긴 화면 · 다른 창이 쥠) false, Windows 밖에서는 늘 false 입니다.
         */
        [[nodiscard]] static bool bringToForeground();

        /** @brief 이 빌드에서 돌 수 없으면(`needsModule` 의 모듈이 꺼짐, Shipping 의 `DevCommand`) 건너뜀(13)으로 끝내고 true 입니다. */
        bool skipIfThisBuildCannotRun();
        /** @brief 시나리오가 선언한 사본 폴더(`<Scratch>`)를 새로 만듭니다. 하나라도 실패하면 읽기 오류(LoadError)로 끝내고 false 입니다 — 원본에 쓰며 돌지 않는다. */
        [[nodiscard]] bool prepareScratchFolders();
        /** @brief 시작 조건이 참이 된 프레임에서 단계마다 등록의 검사 · 준비(입력 단계는 가상 입력으로 옮긴다)를 돌리고 로그 수집을 시작합니다. 실패면 끝 이유 글(어느 단계인지 붙인 보고 줄)입니다 — 길이가 정해지지 않은 보고라 오류 형식이 글이다. */
        [[nodiscard]] expected<void, string> prepare();
        /**
         * @brief `WaitUntil` 이 아직 시나리오 시계를 붙잡아야 하면 true 입니다(이 프레임은 세지 않고 뒤의 입력 이벤트를 한 프레임 밉니다).
         * @details 조건이 참이면 false 이고 그 단계는 끝난다. 시한을 넘으면 시나리오를 `WaitTimeout` 으로 끝낸다(`giveUpWait` — 포기는 끝이다).
         *          그리지 않는 프레임만으로 시한에 닿았으면 한 프레임을 그려 다시 읽고, 그리지 않는 동안 그대로였던 값이 그때 바뀌었으면 `WatchSourceMismatch` 로 끝낸다(`AutomationStepTimeline::startDrawnProbe`).
         */
        [[nodiscard]] bool shouldHoldForCondition( const AutomationStep& step, InputSubsystem& input );
        /**
         * @brief 대기 정책(`_runPolicy`)을 처음 쓸 때 읽습니다(실행기마다 한 번 — 뒤에 올라온 모듈의 정착 조건도 문턱을 받는다). 없거나 틀리면 @p step 의 읽기 오류(LoadError)로 끝내고 nullptr 입니다(기본값이 없다).
         */
        [[nodiscard]] const AutomationRunPolicy* loadRunPolicy( const AutomationStep& step );
        /**
         * @brief 붙잡은 `WaitUntil` 이 벽시계 감시 값을 기다리면 그 활동 수(`AutomationWatchRegistration::_pActivityFunction`)로 정지 시한(`_stallWall`)을 겁니다.
         * @return 계속 붙잡으면 true, 활동 수가 정지 시한 동안 그대로여서 `WaitStalled` 로 끝냈으면(또는 정책을 읽지 못했으면) false 입니다. 활동 수가 없는 감시 값은 늘 true(시한만 본다).
         */
        [[nodiscard]] bool holdWhileWallWatchActive( const AutomationStep& step, string_view watchName );
        /**
         * @brief 지금 붙잡은 `WaitUntil`(@p step, 순번 `_run._nextStepIndex`)을 그리지 않는 프레임으로 기다려도 되면 true 입니다. 붙잡은 첫 프레임에 한 번 정한다(`_run._bSimulationOnlyWait`).
         * @details 감시 값이 그린 프레임을 따르는 것(`AutomationWatchRegistration::needsDrawnFrame`)이 아니어야 한다. 그리지 않은 프레임 뒤의 첫 그린 프레임은 뷰 기록(TAA · 노출)을 버리고 그 사이 렌더 값은 옛 값이라,
         *          뒤 단계가 그 기록을 읽으면(`AutomationScenario::needsDrawnFramesFrom`) 그린다. 벽시계 실행 · 부하 측정(`isLoadMeasured`)은 늘 그린다.
         */
        [[nodiscard]] bool canWaitWithoutDrawing( const AutomationStep& step ) const;
        /**
         * @brief 시계 잡기 조건(`AutomationBlocker`, 저장 검증 같은 백그라운드 작업)이 참이면 이 프레임을 세지 않고 true 입니다 — 시작 전이면 시작을 미룹니다. 입력이 시작하는 프레임과 진행 구간의 모든 프레임은 시작 차단 조건(로딩 화면)도 봅니다.
         * @details 그 프레임은 단계를 돌리지 않고 뒤의 입력 이벤트를 한 프레임 민다(`WaitUntil` 과 같다). 벽시계로 `kClockHoldTimeout` 을 넘기면 시간 초과로 끝낸다.
         */
        [[nodiscard]] bool holdClockForBlockers( InputSubsystem& input );
        /**
         * @brief 앞 `<Screenshot>` 이 아직 그리는 패킷에 실리지 않았고 이 프레임 처음에 할 일(진행 구간 · 입력 · 입력 전 단계)이 있으면 시계를 한 프레임 붙잡습니다.
         * @details 사진은 다음에 그리는 패킷이 찍는다 — 그리지 않는 진행 구간이 먼저 시작하면 사진이 구간 뒤로 밀리고, 입력이 먼저 들면 그 틱이 사진에 든다.
         *          붙잡은 프레임은 그리는 프레임이라 그 패킷이 사진을 싣는다. 처음 할 일이 없는 프레임은 붙잡지 않아 사진 뒤 시나리오 시각이 늘지 않는다.
         */
        [[nodiscard]] bool holdClockForScreenshot( InputSubsystem& input );
        /** @brief 요청한 사진이 아직 렌더 패킷에 실리지 않았으면 true 입니다 — 다음 프레임은 그려야 한다. 다 써졌는지(`hasPendingScreenshot`)는 렌더 스레드의 속도에 달려, 그것으로 걸음을 묶을지 정하면 실행마다 묶음이 달라진다. */
        [[nodiscard]] bool isScreenshotWaitingForPacket() const;
        /** @brief 시작 씬(`requireStartScene`)이 아직 활성이 아니면 true 입니다 — 로드를 요청하고 기다린다. 못 열면 결과를 정하고 true 입니다. */
        [[nodiscard]] bool holdForStartScene();
        /** @brief 끝 정리를 합니다. 가상 입력과 로그 수집을 떼고 요약 줄과 보고를 씁니다. 한 번만 돕니다. */
        void endRun();
        /** @brief 벽시계 감시를 시작합니다(시나리오를 읽기 시작할 때 한 번). 시작 시각(단조 시계 · 유닉스 · 지역 달력 글)을 잡습니다. */
        void markWallStart();
        /**
         * @brief 앞 프레임 끝부터 지금까지 걸린 벽시계를 프레임 하나로 `_timeline` 에 더합니다(`onFrameEnd` 가 프레임마다 한 번).
         * @param stepIndexBefore 이 프레임의 `onFrameEnd` 가 시작할 때의 `_nextStepIndex` — 달라졌으면 단계가 돈 프레임이다
         * @details 종류: 시작 전 · 시계 잡기 조건이 붙잡음 · 조건 대기가 붙잡음 · 단계가 돎 · 돌 단계 없이 `<At>` 시점만 기다림(고정 프레임 대기).
         */
        void recordTimelineFrame( size_t stepIndexBefore );
        /**
         * @brief `<AdvanceSimulation>` 진행 구간(@p frameCount 프레임)이 시작하는 프레임에 한 번 부릅니다 — 그 단계의 실행부는 여기 한 곳이다.
         * @details 그리지 않고 흘릴 프레임 수(`_run._packedAdvanceFrames`)를 정한다 — 시뮬레이션 결과는 같고 렌더만 건너뛴다. 프레임마다 `skipDrawingThisFrame` 이 엔진에 맡긴다.
         *          바로 뒤 단계가 그린 결과를 읽거나(`AutomationScenario::needsDrawnAdvanceTail`) 부하 측정이면 마지막 `AutomationGoldenPolicy::_advanceDrawnFrames` 프레임은 맡기지 않고 그린다
         *          (구간이 그보다 짧으면 모두 그린다). 읽는 단계가 없거나 그 앞에 끝을 그리는 구간이 또 있으면 구간을 모두 맡긴다. `render="true"` 진행은 여기 오지 않는다(`advanceRenderedSimulation`).
         */
        void advanceSimulation( uint32 frameCount );
        /** @brief 부하 시나리오의 `render="true"` 진행 구간이 시작하는 프레임에 한 번 부릅니다(`AutomationStepTimeline::openRenderedAdvanceSpan`, 그리는 수는 `_advanceDrawnFrames`). */
        void advanceRenderedSimulation( uint32 frameCount );
        /** @brief 진행 구간의 그리는 프레임 수(`AutomationGoldenPolicy::_advanceDrawnFrames`)입니다. 정책을 읽지 못했으면 읽기 오류(LoadError)로 끝내고 비어 있습니다. */
        [[nodiscard]] optional<uint32> loadAdvanceDrawnFrames();
        /**
         * @brief 이 프레임을 그리지 않게 엔진의 진행 줄(`FrameSkipSubsystem`)에 맡깁니다(진행 구간의 그리지 않는 프레임마다 한 번). 맡기지 못하면(줄이 거절) 시나리오 실패입니다.
         * @details 구간을 시작할 때 한꺼번에 맡기지 않는다 — 배속 프레임은 호스트 프레임 하나가 시나리오 프레임 여럿이라 맡긴 수가 남아 뒤의 그릴 프레임까지 건너뛴다.
         */
        void skipDrawingThisFrame();
        /**
         * @brief 다음 호스트 프레임에 게임 걸음을 여러 번 돌려도 1 배속과 같은 결과가 나는 실행 · 순간이면 true 입니다(`planNextFrameSteps` 가 묻는다).
         * @details 고정 프레임 시간 · 부하 측정 아님, 게임 시간이 1 배속으로 흐르는 중, 시나리오의 입력이 모두 끝났고 쥔 컨트롤이 없음, 패킷을 기다리는 사진 없음.
         *          런타임 UI · 오디오 · 입력 맵의 시간은 호스트 프레임마다 한 번 실제 경과로 돈다(`GameTimeScaleSubsystem`) — 입력이 남은 동안 걸음을 묶으면 길게 누르기 · 선입력이 다른 걸음에 발동한다.
         */
        [[nodiscard]] bool canPackGameSteps( const InputSubsystem& input ) const;
        /**
         * @brief 다음 호스트 프레임의 게임 걸음 수를 정해 `gv_timeScale` 에 겁니다(`AutomationStepTimeline::planGameSteps`). 프레임 끝에서 부른다 — `FrameTimestep` 은 다음 프레임 맨 앞에서 배율을 읽는다.
         * @details 배속은 시나리오마다 적지 않고 여기 한 곳에서 건다(`gv_scenarioTimeScale`). 건 프레임이 끝나면 `endPlannedSteps` 가 1 로 되돌린다.
         */
        void planNextFrameSteps( const InputSubsystem& input );
        /** @brief 건 배속(`planNextFrameSteps`)을 되돌립니다. 걸지 않았으면 아무것도 하지 않고, 걸음 안에서 게임이 배율을 바꿨으면(슬로 모션) 그 값을 덮지 않습니다. */
        void endPlannedSteps();
        /**
         * @brief 걸음 처리기입니다(`GameTimeScaleSubsystem::registerStepHandler`) — 실행기가 건 배속 프레임의 앞 걸음이 씬 진행까지 끝날 때마다 불립니다.
         * @details 1 배속이면 프레임 끝에서 하는 일(감시 값 표본 · 붙잡은 조건 판정 · 프레임 세기 · 프레임 시한)을 걸음마다 한다(`AutomationStepTimeline::recordGameStep`).
         *          시나리오 · 게임이 건 배율의 걸음은 세지 않는다 — 그때는 호스트 프레임 하나가 시나리오 프레임 하나다.
         */
        [[nodiscard]] GameStepFlow onGameStepEnded();
        /** @brief 시나리오 프레임이 `timeoutFrames` 를 넘었으면 시간 초과로 끝냅니다. 창 닫기를 기다리는 동안과 부하 시나리오는 보지 않습니다(벽시계 시한 · 측정 창이 끝을 정한다). */
        void finishIfFrameTimeoutReached();
        /** @brief 단계 · 시계 잡기 조건이 오래 붙잡고 있으면 무엇을 기다리는지 기다리는 동안 찍습니다(`AutomationTimeLimits::kWaitReportFirst`). */
        void reportOngoingWait();
        /**
         * @brief 시작부터 `wallTimeout` 이 지났으면 시간 초과(12)로 끝냅니다. 부하 시나리오도 본다(측정 창 길이는 상한에 든다).
         * @details 프레임 시한(`timeoutFrames`)은 붙잡은 프레임(`waitUntilReady` · 시계 잡기)을 세지 않아, 붙잡힌 채로는 영영 끝나지 않고 테스트의 프로세스 시한(보고 없는 kill)까지 간다.
         *          이 감시는 프레임이 도는 동안만 본다 — 프레임 자체가 멈춘 행은 행 감시 스레드(`AutomationHangWatchdog`)가 상한 + 유예 뒤에 잡는다.
         */
        void finishIfWallClockExceeded();
        /** @brief 시작부터 지난 벽시계 시간에서 셰이더 컴파일로 바빴던 시간을 뺀 값입니다. 벽시계 감시가 재는 시간이다(행 감시 스레드도 같은 규칙). */
        [[nodiscard]] Duration readElapsedWithoutCompile() const;
        /** @brief 단조 시각에서 프로세스 동안 컴파일로 바빴던 시간을 뺀 시각입니다. 붙잡기 시한(`WaitUntil timeoutWall` · 시계 잡기)과 대기 보고가 읽는다(차이만 쓴다). */
        [[nodiscard]] MonotonicNanoseconds readNowWithoutCompile() const;
        /** @brief 지금 자리 한 줄(`시나리오 · 백엔드 · step N 단계 · f프레임` — 창 제목과 같은 글)입니다. */
        string describeRunPosition() const;
        /** @brief 크래시 보고에 싣는 자리(`Scenario` 키 — 시나리오 · 백엔드 · 단계 · 프레임)를 갱신합니다. 크래시 · 행 뒤 덤프가 어느 시나리오의 어느 단계였는지 알려 준다. */
        void updateCrashContext( string_view note = {} );
        /** @brief 이 실행의 재현 명령입니다 — 세션이 넘긴 재료에 이 시나리오의 `<Launch>` 변수를 더해 짓습니다. 재료에 시나리오가 없으면 빈 글. */
        string makeReproduceCommand() const;
        /**
         * @brief 행 감시 스레드를 띄웁니다. 감시가 켜져 있고(`armHangWatchdog`) 시나리오를 읽었을 때만 띄웁니다.
         * @details 부하 시나리오도 본다 — 측정 창 길이는 상한(`computeWallLimit`)에 든다. 스레드는 `endRun` 이 내린다.
         */
        void startHangWatchdog();
        /** @brief 부하 측정 창이 닫혔으면 true 입니다 — 측정 세션이 보고를 냈거나, 재지 않는 실행이 창을 열었다(채울 창이 없다). 부하 시나리오가 아니면 false 입니다. */
        [[nodiscard]] bool isLoadWindowClosed() const;
        /** @brief 프레임 시간을 재는 부하 실행이면 true 입니다. 재지 않는 부하 실행(`_bCheckOnly`)은 보통 시나리오처럼 배속 · 그리지 않는 진행을 받는다. */
        [[nodiscard]] bool isLoadMeasured() const;
        /** @brief 쓰기 입구 게이트를 쥡니다(이미 쥐었으면 아무것도 하지 않습니다). 시나리오가 `scratch/` 밖의 에셋 원본에 쓰면 거절된다. */
        void ensureWriteFilter();
        /** @brief 쥔 쓰기 입구 게이트를 놓습니다. 쥐지 않았으면 아무것도 하지 않습니다. */
        void releaseWriteFilter();
        /**
         * @brief 시작 전 기다리는 동안 게임 시간을 멈춥니다(`GameTimeScaleSubsystem` 정지 요청). 시작 · 끝 · 소멸이 구독(`_startPause`)을 풉니다.
         * @details 시작 조건(씬 플레이 · 차단 조건 · 앞 단계의 백그라운드 작업)을 기다리는 프레임 수는 로드 속도 · 백엔드 · 체인의 앞 단계에 달린다. 그동안 게임이 돌면
         *          물리 · 애니메이션이 그 수만큼 앞서 같은 시나리오가 혼자와 체인에서 다른 상태로 시작했다(boat 가 dx11 체인에서만 다른 사진). 언리얼 기능 테스트도
         *          월드 시간은 BeginPlay 뒤 테스트가 시작될 때부터 센다.
         */
        void holdGameTimeUntilStart();
        /**
         * @brief 렌더 정착(`<Screenshot stability="Render">` · `<WaitRenderStable/>`)을 기다리는 동안 게임 시간을 멈춥니다(`GameTimeScaleSubsystem` 정지 요청, `_renderStablePause`).
         * @details 렌더러 시계 · 지터 순번은 그린 프레임마다 나아가고 에셋 로드 · 씬 틱(경과 0)도 돈다. 그래서 TAA 는 멈춘 장면을 지터만 바꿔 쌓아 수렴하고, 사진은 단계를 적은 순간의 장면을 찍는다.
         *          언리얼 스크린샷 기능 테스트가 시간을 고정(`FAutomationScreenshotOptions::OverrideTimeTo`)하고 지연 프레임을 더 그린 뒤 찍는 자리다.
         *          대기 단계가 놓이면 풀고, 사진은 그 사진을 패킷에 실은 뒤 푼다(`forwardPendingScreenshot`). 포기 · 끝도 푼다.
         */
        void holdGameTimeUntilRenderStable();
        /**
         * @brief 정착 감시 값(`Assets.Pending`)의 `<WaitUntil>` 이 붙잡는 동안 게임 시간을 멈춥니다(`GameTimeScaleSubsystem` 정지 요청, `_assetWaitPause`). 대기가 끝나면 풉니다.
         * @details 기다린 프레임 수는 프로세스가 그 에셋을 처음 읽는지에 달린다. 그동안 게임이 돌면 뒤 단계가 실행마다 다른 게임 시각에서 이어졌다(시작 전 대기 `holdGameTimeUntilStart` 와 같은 까닭).
         *          부하 측정은 실제 게임의 프레임을 재므로 멈추지 않는다.
         */
        void holdGameTimeUntilAssetsReady();
        /**
         * @brief 앞 단계가 바꾼 상태를 그린 표본을 읽으려고 한 프레임 미룬 동안 게임 시간을 멈춥니다(`_drawnSamplePause`). 다음에 단계를 도는 프레임 끝이 풉니다.
         * @details 흐르게 두면 읽는 단계가 있는 길만 게임이 한 걸음 앞선다(`game.simulation.advance_simulation` 이 두 길의 변환 해시를 견준다). 부하 측정은 멈추지 않는다.
         */
        void holdGameTimeForDrawnSample();
        /**
         * @brief 활성 씬의 등장 디더(도착한 메시가 `MeshComponent::_appear` 동안 서서히 나타나는 램프)를 끝냅니다 — 에셋 일 0 을 기다리는 대기가 붙잡는 프레임마다 부릅니다.
         * @details 부르는 대기는 렌더 정착(`<Screenshot stability="Render">` · `<WaitRenderStable/>`)과 정착 감시 값(`AutomationWatchRegistration::_bRenderStableOrder`, `Assets.Pending`)의 `<WaitUntil>` 이다.
         *          디더는 다 읽힌 메시의 연출인데 에셋 일(`PrimitiveRegistry::countAssetWaiters`)에 세어, 씬을 열 때마다 그 길이(0.4 초 = 24 프레임)를 그리며 기다렸다. 게임 시간을 멈춘 정착 대기는
         *          경과 0 이라 끝나지도 않는다. 로드 대기는 남는다. 언리얼이 카메라 컷에서 거리 페이드 전환을 끄는(`bDisableDistanceBasedFadeTransitions`) 자리다.
         */
        void finishAppearDither() const;
        /** @brief 감시 스레드가 읽을 스냅샷을 갱신합니다(@p position 은 `describeRunPosition`). 감시가 돌고 있지 않으면 아무것도 하지 않습니다. */
        void publishHangSnapshot( string_view position );
        /** @brief 요청한 스크린샷이 아직 다 써지지 않았으면 true 입니다(패킷에 싣기 전이거나 렌더 스레드 · 워커가 덜 썼다). */
        [[nodiscard]] bool hasPendingScreenshot() const { return _run.hasPendingScreenshot(); }

    private:
        AutomationScenario            _scenario;
        VirtualInputScript            _inputScript;
        Subscription                  _startPause;        ///< 시작 전 게임 시간 정지 요청(`holdGameTimeUntilStart`)
        Subscription                  _renderStablePause; ///< 렌더 정착을 기다리는 동안의 게임 시간 정지 요청(`holdGameTimeUntilRenderStable`)
        Subscription                  _assetWaitPause;    ///< 에셋 일 0 을 기다리는 동안의 게임 시간 정지 요청(`holdGameTimeUntilAssetsReady`)
        Subscription                  _drawnSamplePause;  ///< 그린 표본을 읽으려고 미룬 프레임의 게임 시간 정지 요청(`holdGameTimeForDrawnSample`)
        Subscription                  _virtualInput;      ///< `_inputScript` 의 붙임(`InputSubsystem::attachVirtualInput`). 끝(`endRun`)이나 소멸이 풀고, 이 실행이 부른 재생도 함께 떨어진다
        AutomationEvaluator           _evaluator;         ///< 판정 상태 · 비교(실패 · 미확정 · 로그 게이트 · 감시 값 이력). 시간 · 입력은 모른다
        AutomationStepTimeline        _run;               ///< 진행 상태(프레임 · 단계 순번 · 대기 · 시한 · 스크린샷 대기열). 판정은 읽지 않는다
        AbsolutePath                  _reportPath;        ///< JSON 보고를 쓸 경로(`AutomationReportParams::write`). 비면 쓰지 않는다 — 행 감시도 같은 자리에 쓴다
        AutomationTimeline            _wallProfile;       ///< 벽시계가 프레임 종류(고정 대기 · 조건 대기 · 단계 …)별로 어디에 쓰였는지(보고의 `timeline`)
        AbsolutePath                  _outputFolder;
        Subscription                  _writeFilterRegistration; ///< 쥔 쓰기 입구 게이트(`AutomationScratchWorkspace::registerWriteFilter` — `endRun` 이나 소멸자가 놓는다)
        string                        _startedAt;               ///< 벽시계 시작 지역 시각 글(`2026-10-26 14:03:11`). 얻지 못하면 빈 글
        AutomationReproduceInput      _reproduceInput;          ///< 보고의 재현 명령 재료(`setReproduceInput`). 이 시나리오의 `<Launch>` 변수는 보고를 쓸 때 더한다
        AutomationHangPayload         _hangPayload;             ///< 감시 스레드에 넘기는 스냅샷의 게임 스레드 쪽 사본(바뀌지 않는 칸은 시작할 때 한 번 채운다)
        AutomationHangWatchdog        _hangWatchdog;            ///< 프레임이 멈춘 행을 잡는 감시 스레드(`armHangWatchdog` 로 켠 실행만)
        InputSubsystem*               _pInputSubsystem;         ///< 시작 프레임에 받은 입력 관리자(`onFrameBegin`)
        int64                         _startedUnixMs;           ///< 시작 시각의 유닉스 밀리초(보고용)
        Duration                      _wallLimit;               ///< 이 실행의 벽시계 상한 — 시나리오의 `wallTimeout` + 단계 종류별 예산 + 조건 대기의 제 시한(`computeWallLimit`)
        string                        _startScenePath;          ///< 시작 조건 전에 열 씬(`requireStartScene`). 열렸으면 비운다
        TaskFuture<SceneHandle>       _startSceneLoad;          ///< 시작 씬의 로드 요청(요청 전이면 무효)
        optional<AutomationRunResult> _runResult;               ///< 끝난 판정(도는 중이면 없다 — `isActive`). 결과 · 종류 · 까닭이 한 값이라 따로 놀지 않는다
        AutomationFrameStats          _frameStats{};            ///< 벤치마크 구간의 프레임 시간(`BeginFrameStats` … `EndFrameStats`)
        /// 대기 정책(`Config/Dev/DevConfig.json:_scenarioRun`: 정지 시한 · 정착 조건의 문턱). 렌더 정착 · 활동 수가 있는 벽시계 감시 값을 처음 기다릴 때 읽으므로(`loadRunPolicy`) 둘을 기다리지 않는 재생(데모)은 그 파일이 없어도 돈다
        optional<AutomationRunPolicy> _runPolicy{};
        uint8                         _bStarted        : 1;
        uint8                         _bEnded          : 1;
        uint8                         _bHangWatchArmed : 1; ///< `armHangWatchdog` 를 불렀다(실제 프로세스를 끝낼 수 있는 감시라 세션만 켠다)
        /// 시나리오의 입력이 끝까지 쥔 채 남기는 컨트롤이 있다(`VirtualInputScript::hasHeldControlAtEnd`, `prepare` 가 정한다) — 배속을 걸지 않는다
        uint8                  _bInputHoldsControl : 1;
        uint8                  _bLoadCheckStarted  : 1; ///< 재지 않는 부하 실행이 창을 열었다(`<BeginLoadWindow/>`)
        [[maybe_unused]] uint8 _reserved           : 3;
        AutomationLoadRequest  _loadRequest{}; ///< 띄운 쪽이 정한 부하 실행(`startFromPath`)
        /// 단계가 덮어쓰기 전에 맡긴 (절대 경로, 원본 글) — 끝(`endRun` · 소멸자)이나 `<RestoreOverwrites/>` 가 되돌린다(`restoreFileAtEnd`)
        vector<pair<AbsolutePath, string>> _listFileRestore{};
    };
} // namespace sw
