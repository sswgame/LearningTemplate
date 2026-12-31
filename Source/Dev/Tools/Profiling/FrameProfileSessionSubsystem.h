/**
 * @file FrameProfileSessionSubsystem.h
 * @brief `-gv_profileFrames=N` · `-gv_profileSeconds=S` 계측 한 회분입니다(워밍업 버리기 → 측정 → 보고 → 종료 요청). 개발 도구(`DevTools`)에 있다 — 배포 호스트는 DevTools 를 링크하지 않는다.
 * @details 엔진이 들면 배포 바이너리에 계측 실행 · 테스트용 변수가 실린다. 계측의 재료(`FrameProfilerSubsystem` · 보고 형식
 *          `FrameProfileReport` · GPU 메모리 표)는 엔진에 두고, 언제 재고 언제 끝낼지는 개발 도구가 프레임 끝 훅(`DevToolsHostSubsystem::onFrameEnd`)에서 정한다 —
 *          언리얼 `stat startfile` · `-benchmark` 처럼 계측 실행은 개발 쪽의 일이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/Frame/EngineFrameListener.h"
#include "Engine/Diagnostics/Profiling/FrameProfileReport.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FrameProfilerSubsystem;
    class IEngineRenderer;
    class TraceRecorder;

    /**
     * @class FrameProfileSessionSubsystem
     * @brief 프레임 프로파일 한 회분의 진행 상태를 들고 판정합니다. 개발 도구가 기동 단계 범위에 하나 둔다(`DevToolsHostSubsystem::addStartupSubsystems`).
     * @details 목표는 프레임 끝마다 읽는다 — 실행 인자로 준 목표는 첫 프레임 끝에, 부하 시나리오의 `<BeginLoadWindow/>` 프레임에
     *          넣은 목표(`<Load frames>` → `gv_profileFrames`)는 그 프레임 끝에 측정을 연다. 목표를 채우면 보고하고 종료 코드(통과)를 낸다.
     * @note `FrameProfilerSubsystem` 의 프레임 마감(`endFrame`)은 여기서 부르지 않습니다. 프레임 경계는 엔진 루프의 일이고 이 타입은 판정만 합니다. 루프가 먼저 마감한 뒤 훅이 부릅니다.
     */
    REFLECT( DevReflect )
    class FrameProfileSessionSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "FrameProfileSessionSubsystem", MemoryTag::EngineMisc );

        /**
         * @brief 통계에서 버리는 초반 프레임 수입니다.
         * @details 셰이더 컴파일 · PSO 생성 · 트랜지언트 할당이 첫 프레임들을 크게 부풀립니다. 섞으면
         *          평균이 그 한 번에 끌려가 아무것도 읽을 수 없습니다.
         */
        static constexpr uint64 kWarmupFrames = 60;

        /** @brief 히치로 세는 프레임 간격 임계값(마이크로초) — 60 Hz 한 주기 · 두 주기 · 100 ms 입니다. 보고(`FrameProfileReport::_listHitchCount`)와 로그 줄이 이 배열을 돌아, 임계값을 더하면 여기 한 곳이다. */
        static constexpr int64 kArrHitchThresholdMicro[] = { 16667, 33333, 100000 };

        /** @brief 프레임 간격 히스토그램의 고운 칸 너비(마이크로초)입니다. 165 Hz 한 주기(6.06 ms)를 60 칸으로 나눌 만큼 잘다. */
        static constexpr int64 kPacingBinMicro = 100;
        /** @brief 고운 칸 수입니다(0 ~ 100 ms). */
        static constexpr uint32 kPacingFineBinCount = 1000;
        /** @brief 100 ms 를 넘는 간격의 칸 너비(마이크로초)입니다. 고운 칸만 두면 그 위의 p95 가 99.95 ms 로 잘려 퇴행을 못 본다. */
        static constexpr int64 kPacingCoarseBinMicro = 10000;
        /** @brief 거친 칸 수입니다(100 ms ~ 10 s). 넘는 간격은 마지막 칸에 넣는다(놓침 수는 마지막 칸도 센다). */
        static constexpr uint32 kPacingCoarseBinCount = 990;
        /** @brief 프레임 간격 히스토그램의 전체 칸 수입니다. */
        static constexpr uint32 kPacingBinCount = kPacingFineBinCount + kPacingCoarseBinCount;

        /**
         * @struct FramePacing
         * @brief 측정 창의 프레임 페이싱 — 중앙 간격과 그 1.5 배 · 2.5 배를 넘은 프레임 수입니다.
         * @details VSync 를 켜면 중앙 간격이 곧 화면 주기다. 1.5 배를 넘은 프레임은 주기를 하나 이상, 2.5 배는 둘 이상 놓쳤다.
         *          고정 문턱(`kArrHitchThresholdMicro`, 60 Hz 기준)은 165 Hz 에서 주기 둘을 놓쳐도 세지 않는다 — 주사율을
         *          묻지 않고 측정에서 주기를 얻는다. VSync 를 끄면 중앙 간격은 프레임 비용이고 이 수는 그 대비 튐이다.
         */
        struct FramePacing
        {
            int64  _medianMicro{ 0 };          ///< 중앙 간격(그 칸의 가운데 값). 프레임이 없으면 0
            int64  _p95Micro{ 0 };             ///< p95 간격(그 칸의 가운데 값). 부하 예산(`Scripts/verify/LoadBudgets.json`)이 보는 프레임 시간이다. 프레임이 없으면 0
            uint32 _overOneAndHalfMedian{ 0 }; ///< 칸 아래 끝이 중앙 간격의 1.5 배 이상인 프레임 수
            uint32 _overTwoAndHalfMedian{ 0 }; ///< 칸 아래 끝이 중앙 간격의 2.5 배 이상인 프레임 수
        };

        /** @brief 측정 창을 나누는 메모리 회차 수입니다. */
        static constexpr uint32 kMemoryRoundCount = 10;
        /**
         * @brief 기울기에서 버리는 앞 회차 수입니다. 창의 앞 절반은 캐시 · 풀 · 개체마다의 버퍼가 차는 동안이고, 누수는 뒤 절반에서도 같은 만큼 는다.
         * @details 하나만 버리면 군중 200 명을 한 바퀴 새로 만드는 데 두 회차가 넘게 걸려 고른 채움이 누수로 보인다(locomotion_2d 는 열 배 긴 창에서 평평하다).
         */
        static constexpr uint32 kMemoryWarmupRoundCount = kMemoryRoundCount / 2;
        /** @brief GPU 자원의 메모리 줄 이름입니다(CPU 태그 이름과 겹치지 않는다). */
        static constexpr const utf8* kGPUMemoryTagName = "GPU";

        /** @struct MemoryCurve @brief 메모리 태그 하나의 회차별 최솟값입니다. 프레임마다 지금 살아 있는 양을 넣는다. */
        struct MemoryCurve
        {
            vector<LeakCurvePoint> _listRound{};    ///< 회차마다 살아 있는 바이트 · 블록 수의 최솟값
            uint64                 _peakBytes{ 0 }; ///< 넣은 값의 최고치

            /** @brief 회차 @p roundIndex 의 프레임 하나에서 본 값 @p live 를 넣습니다. */
            void record( uint32 roundIndex, const LeakCurvePoint& live );
            /** @brief 처음 · 끝 회차의 값과 기울기를 @p outRow 에 씁니다. 넣은 값이 없으면 그대로 둡니다. */
            void writeTo( FrameProfileMemoryTag& outRow ) const;
        };

        /** @brief @p pEngineRenderer 는 GPU 메모리 표 · RHI 이름을 묻는 창구다(렌더러가 없는 전용 서버 같은 호스트는 nullptr). @p traceRecorder 는 측정 창 전체의 트레이스를 모은다. */
        FrameProfileSessionSubsystem( IEngineRenderer* pEngineRenderer, TraceRecorder& traceRecorder );
        FrameProfileSessionSubsystem( const FrameProfileSessionSubsystem& )            = delete;
        FrameProfileSessionSubsystem& operator=( const FrameProfileSessionSubsystem& ) = delete;

        /**
         * @brief 프레임 마감 뒤 한 번 부릅니다(개발 도구의 프레임 끝 훅). 목표가 새로 생겼으면 측정을 열고, 채우면 보고(로그 · GPU 메모리 표 · 캐시 표 ·
         *        `-gv_profileReportPath` JSON)를 낸 뒤 종료 코드(통과)를 돌려줍니다.
         * @param activeSceneID 보고에 적을 활성 씬 식별자(`EngineFrameContext::_activeSceneID`)
         */
        EngineFrameExit onFrameEnd( string_view activeSceneID );

        /**
         * @brief 보고를 낸 프레임에 종료 코드를 낼지 정합니다(기본 true — 실행 인자 `-gv_profileFrames` · `-gv_profileSeconds` 계측은 측정이 곧 실행 전체다).
         * @details 부하 시나리오는 끄고 끝을 실행기가 정한다 — 측정 창(벽시계)과 판정 단계(시뮬레이션 시계)가 따로 흘러, 느린 기계에서 창이 먼저 닫히면
         *          판정이 돌기 전에 프로세스가 끝났다. 언리얼 CSV 프로파일러의 `-csvExitOnCompletion` 과 같은 자리다(끝은 테스트 컨트롤러가 쥔다).
         */
        void setExitOnCompletion( bool bExit ) { _bExitOnCompletion = bExit ? SW_TRUE : SW_FALSE; }
        /** @brief 보고에 적을 부하 시나리오의 규모입니다(`AutomationRunner::startLoadWindow`). */
        void setLoadScale( uint32 loadScale ) { _loadScale = loadScale; }
        /**
         * @brief 새 측정 창을 받을 수 있게 합니다. 열려 있던 창은 보고 없이 닫습니다. 한 프로세스가 부하 규모를 차례로 잴 때 규모마다 부른다(`AutomationRunner::startLoadWindow`).
         * @details 목표(`gv_profileFrames`)를 넣은 프레임의 끝에 새 창이 열린다. 부르지 않으면 보고를 한 번 낸 세션은 다시 열리지 않는다(실행 인자 계측은 창 하나가 실행 전체다).
         */
        void resetMeasureWindow();
        /** @brief 측정 창을 닫고 보고를 냈는가입니다. */
        bool isCompleted() const { return _bReported == SW_TRUE; }

    private:
        /**
         * @brief `-gv_profileFrames` · `-gv_profileSeconds` 를 읽어 계측을 시작합니다. 앱 루프가 포커스와 상관없이 전속으로 돌도록 페이싱 요청이 `Auto` 면 `FullSpeed` 로 둔다
         *        (`gv_framePacing` — 배경 창의 상한이 측정을 흐리지 않게).
         */
        void begin();
        /** @brief 측정 창 하나를 진행합니다. 보고를 냈으면 true 입니다. */
        bool advance();
        /** @brief 보고를 낸 프레임에 엔진 쪽 표(GPU 메모리 · 캐시 적중)를 남기고 `-gv_profileReportPath` 에 JSON 을 씁니다(경로가 비면 쓰지 않는다). */
        void reportEngineTables( string_view activeSceneID );
        /** @brief 측정 창의 프레임당 할당 수(`_report` 의 값)와(켰다면) 콜스택별 상위 자리를 로그로 남깁니다. `fillReport` 뒤에 부른다. */
        void reportAllocations( uint64 frames ) const;
        /**
         * @brief 측정 창 안 게임 스레드 프레임 간격(벽시계) 하나를 히치 꼬리에 더합니다. 지금까지 가장 긴 프레임이면 @p profiler 가 마지막으로 접은 프레임의 구간 표를 잡아 둡니다
         *        (창 전체의 구간 표는 모든 프레임을 섞어 어느 구간의 끊김인지 가르지 못한다).
         */
        FUNCTION( TestCallable )
        void recordFrameInterval( int64 intervalMicro, const FrameProfilerSubsystem& profiler );
        /** @brief 측정 창 안 프레임 하나의 살아 있는 메모리(CPU 태그마다 · GPU 자원)를 회차 @p roundIndex 에 더합니다. */
        void recordMemoryRound( const MemoryProfiler& memory, uint32 roundIndex );
        /**
         * @brief 히치 꼬리 줄(`[Profile] hitch`)과 페이싱 줄(`[Profile] pacing`)을 `_report` 의 값으로 남깁니다 — 최악 프레임들, 임계값을 넘은 프레임 수, 중앙 간격 대비 놓친 주기.
         *        평균 · 백분위 표가 가리는 한 번의 긴 프레임을 본다. `fillReport` 뒤에 부른다.
         */
        void reportHitches() const;
        /** @brief 측정 창의 값(벽시계 · 히치 · 페이싱 · 할당 · 구간 표)을 `_report` 에 담습니다. 로그 표와 같은 값이다. */
        void fillReport( const FrameProfilerSubsystem& profiler, uint64 frames, int64 elapsedMicro );
        /**
         * @brief 창을 닫습니다 — 제가 연 트레이스 기록 · 계측 요청을 놓고, 측정을 위해 바꾼 실행 설정(페이싱 · 할당 추적 · 콜스택 추적)을 측정 전 값으로 되돌립니다.
         * @details 보고 뒤에도 실행이 이어지면(부하 시나리오 `setExitOnCompletion( false )`) 측정용 전속 페이싱과 할당 추적 비용이 남은 실행 내내 붙었다.
         */
        void closeMeasureWindow( FrameProfilerSubsystem& profiler );
        /**
         * @brief 측정 창을 닫을 때인가입니다. 프레임 목표와 시간 목표 가운데 먼저 닿는 쪽이 닫습니다(0 인 목표는 보지 않습니다).
         * @details 프레임 상한이 없는 실행은 초당 프레임 수가 장면마다 수십 배 달라 "N 프레임" 이 몇 초인지 모릅니다 — 오래 도는 테스트(soak)은
         *          시간으로 끊습니다(`-gv_profileSeconds`).
         */
        FUNCTION( TestCallable )
        static bool isMeasureWindowDone( uint64 frames, uint64 frameTarget, int64 elapsedMicro, int64 secondsTarget );
        /**
         * @brief 측정 프레임 @p frameNumber(1 부터 센 창 안의 프레임)가 드는 메모리 회차(0 ~ `kMemoryRoundCount` - 1)입니다.
         * @details 프레임 목표가 없거나(시간으로 끊는 실행) 회차 수보다 작으면 비어 있다 — 몇 프레임이 한 회차인지 미리 알 수 없어 기울기를 내지 않는다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static optional<uint32> findMemoryRound( uint64 frameNumber, uint64 frameTarget );
        /** @brief 간격(마이크로초)이 드는 칸 번호입니다. 범위 밖은 처음 · 마지막 칸입니다. */
        FUNCTION( TestCallable )
        static uint32 findPacingBinIndex( int64 intervalMicro );
        /** @brief 간격 히스토그램(@p binCount 칸, 칸 폭은 `getPacingBinLowerMicro`)에서 페이싱 · p95 를 구합니다. 순수 함수입니다. */
        FUNCTION( TestCallable )
        static FramePacing computePacing( const uint32* pArrBin, uint32 binCount );

    private:
        /** @struct MeasureWindow @brief 측정 창 하나가 모으는 값입니다. `begin` 이 통째로 새로 만들어 앞 창의 값이 다음 창에 남지 않습니다. */
        struct MeasureWindow
        {
            uint64 _allocationCountAtStart{ 0 }; ///< 측정 구간이 시작될 때의 할당 횟수 누계. 프레임당 할당 수는 보고 시점 값과의 차이다
            /**
             * @brief 측정 구간이 시작된 단조 시각입니다.
             * @details 구간 표는 스레드마다 일한 시간이라 "프레임이 실제로 몇 us 마다 나오나" 를 답하지 못합니다. 게임 스레드가
             *          빨라져 렌더 스레드의 구간이 늘어 보일 때(경합인지 회귀인지) 가르려면 측정 구간 전체의 벽시계가 필요합니다.
             */
            MonotonicNanoseconds          _measureStart{};
            vector<int64>                 _listWorkerIdleNanosAtStart{};                               ///< 측정 구간이 시작될 때 워커마다의 유휴 누계(`TaskSubsystem::getWorkerIdleNanos`)
            MonotonicNanoseconds          _lastFrameEnd{};                                             ///< 앞 프레임이 끝난 단조 시각
            int64                         _arrWorstFrameMicro[FrameProfileReport::kWorstFrameCount]{}; ///< 가장 긴 프레임 간격들(마이크로초, 큰 순)
            uint32                        _arrHitchCount[SW_COUNT_OF( kArrHitchThresholdMicro )]{};    ///< `kArrHitchThresholdMicro` 의 임계값마다 넘은 프레임 수
            uint32                        _arrPacingBin[kPacingBinCount]{};                            ///< 프레임 간격 히스토그램(칸 폭은 `getPacingBinLowerMicro`). 할당 없이 중앙값과 놓친 주기를 구한다
            vector<FrameStatsScopeSample> _listWorstFrameScope{};                                      ///< 가장 긴 프레임(`_arrWorstFrameMicro[0]`)의 구간 표
            vector<MemoryCurve>           _listTagCurve{};                                             ///< CPU 메모리 태그마다의 회차 곡선(태그 순서, 할당을 세지 않으면 비어 있다)
            MemoryCurve                   _gpuCurve{};                                                 ///< GPU 자원의 회차 곡선(디바이스가 없으면 비어 있다)
            bool                          _bWarmedUp{ false };                                         ///< 워밍업 구간을 이미 버렸다
            bool                          _bAllocationTrackingStarted{ false };                        ///< 측정 구간에서 할당 추적을 켰다(보고 뒤 세부 추적을 끈다)
            bool                          _bTraceRecordingStarted{ false };                            ///< 트레이스 기록(`-gv_profileTracePath`)을 이 창이 열었다(그것만 닫는다)
            bool                          _bTrackingWasEnabled{ false };                               ///< 측정 전 할당 추적이 켜져 있었다(보고 뒤 그대로 돌린다)
            bool                          _bDetailedTrackingWasOn{ false };                            ///< 측정 전 콜스택 추적이 켜져 있었다
        };

        /** @brief GPU 메모리 표 · RHI 이름을 묻는 창구입니다. 렌더러가 없는 호스트는 nullptr 입니다. */
        IEngineRenderer* _pEngineRenderer;
        /** @brief 측정 창 전체의 트레이스(`-gv_profileTracePath`)를 모으는 기록기입니다(`ProfilerLaunchSubsystem` 소유). */
        TraceRecorder& _traceRecorder;
        /** @brief 측정할 프레임 수입니다. 0 이면 프레임 수로 끊지 않습니다(시간 목표만 있을 때). */
        uint64 _frameTarget;
        /** @brief 측정할 시간(초)입니다. 0 이면 시간으로 끊지 않습니다. */
        int64 _secondsTarget;
        /** @brief 지금 창이 모은 값입니다. */
        MeasureWindow _window;
        /** @brief 측정 창의 기계 판독 보고입니다(`fillReport` 가 채우고 `reportEngineTables` 가 쓴다). */
        FrameProfileReport _report;
        /** @brief 부하 시나리오의 규모입니다(`setLoadScale`, 아니면 0). */
        uint32 _loadScale;
        /** @brief 측정 동안 건 계측 켜 둘 요청입니다(보고 뒤 놓는다). */
        FrameProfilerEnableRequest _profilerRequest;
        uint8                      _bActive           : 1; ///< 계측을 시작했다(프레임 · 시간 목표 가운데 하나라도 있었다)
        uint8                      _bReported         : 1; ///< 보고를 이미 냈다 — 프레임마다 다시 찍지 않는다
        uint8                      _bExitOnCompletion : 1; ///< 보고를 낸 프레임에 종료 코드(통과)를 낸다(`setExitOnCompletion`)
        uint8                      _bPacingOverridden : 1; ///< `begin` 이 `gv_framePacing` 을 `Auto` 에서 `FullSpeed` 로 바꿨다(보고 뒤 되돌린다)
        [[maybe_unused]] uint8     _reserved          : 4;
    };
} // namespace sw
