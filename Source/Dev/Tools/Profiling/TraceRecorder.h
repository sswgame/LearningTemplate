/**
 * @file TraceRecorder.h
 * @brief 프로파일러 타임라인을 언제 모으고 언제 파일로 끝내는지 정하는 트레이스 기록기입니다 — 긴 캡처 · 느린 틱 자동 캡처 · 종료 트레이스.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DevCommandFailure;
    class DevCommandReply;
    class Duration;
    class FrameProfilerSubsystem;

    /**
     * @class TraceRecorder
     * @brief 캡처의 상태와 규칙(끝 시각 · 저장 간격 · 파일 수 상한)을 듭니다. `ProfilerLaunchSubsystem` 이 하나 든다.
     * @details 프로파일러는 켜 둘 요청과 타임라인만 내준다. 캡처는 개발 도구만 하므로 상태도 여기 있다(언리얼 `FTraceAuxiliary` 가 트레이스 세션 상태를 stats 와 따로 드는 자리).
     *          시작 · 끝 · 갱신 · 조회는 모두 게임 스레드다. 파일 형식은 `ProfilerTraceFile` 이 정한다.
     */
    REFLECT( DevReflect )
    class TraceRecorder
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 긴 캡처의 스레드당 사건 수 기본 예산입니다(사건 24 B — 스레드마다 약 24 MB). */
        static constexpr uint32 kDefaultEventBudgetPerThread = 1000000;
        /** @brief 느린 틱을 넘긴 뒤 몇 프레임을 더 모아 저장하는가입니다 — 원인이 틱 뒤에 이어지는 것(밀린 일)도 보이게. */
        static constexpr uint32 kSlowFrameFramesAfter = 3;
        /** @brief 프로세스 하나가 남기는 느린 틱 파일 수 상한입니다(디스크를 채우지 않게). */
        static constexpr uint32 kSlowFrameMaxFileCount = 20;

        /**
         * @class TimelineHold
         * @brief 계측과 링 버퍼 기록을 함께 켜 두는 칸입니다. 놓을 때 제가 켠 기록만 끕니다(에디터 Timeline 탭이 켠 기록은 둔다).
         */
        class TimelineHold
        {
        public:
            /** @brief 켜 둡니다. 쥔 동안 다른 쪽이 끈 기록도 다시 켭니다. @return 이미 기록 중이었으면 true */
            bool hold( FrameProfilerSubsystem& profiler );
            /** @brief 놓습니다. 쥐지 않았으면 아무것도 하지 않습니다. */
            void release( FrameProfilerSubsystem& profiler );

        private:
            FrameProfilerEnableRequest _request;
            uint8                      _bStarted{ SW_FALSE }; ///< 이 칸이 기록을 켰다
        };

        /** @brief @p profiler 의 타임라인을 모은다. 이 객체보다 오래 산다. */
        explicit TraceRecorder( FrameProfilerSubsystem& profiler );
        TraceRecorder( const TraceRecorder& )            = delete;
        TraceRecorder& operator=( const TraceRecorder& ) = delete;

        /**
         * @brief @p length 동안 처음부터 모아 끝나면 저장하는 긴 캡처를 시작합니다(링 버퍼의 최근 몇 프레임과 따로).
         * @param length 0 이하면 시간 제한이 없고 `finishRecording` 이 끝냅니다(측정 창에 맞춰 끝내는 `-gv_profileTracePath`).
         * @param path 비면 `ProfilerTraceFile::makeDefaultPath`
         * @param budget 스레드당 사건 수 상한(0 이면 기본값). 넘으면 거기서 멈추고 잘림 표지를 남깁니다 — 오래된 것을 버리지 않습니다.
         * @return 시작했으면 그 답 글, 이미 진행 중이면 까닭을 담은 실패
         */
        [[nodiscard]] expected<DevCommandReply, DevCommandFailure> startRecording( Duration length, const AbsolutePath& path, uint32 budget );
        /** @brief 긴 캡처가 진행 중이면 true 입니다. */
        bool isRecording() const { return _longCapture.has_value(); }
        /** @brief 긴 캡처의 시간이 다 됐으면 멈추고 저장합니다. 프레임 끝마다 부릅니다. */
        void updateRecording();
        /**
         * @brief 진행 중인 긴 캡처를 지금 멈추고 저장합니다.
         * @return 파일을 썼으면 true(진행 중이 아니었거나 사건이 없거나 쓰기에 실패하면 false — 이유는 로그에)
         */
        [[nodiscard]] bool finishRecording();

        /**
         * @brief 느린 틱 자동 캡처입니다 — @p budgetMilliseconds 가 0 보다 크면 타임라인 링 버퍼를 켜 두고, 틱 본문이 그만큼을 넘으면
         *        `kSlowFrameFramesAfter` 프레임 뒤 링 버퍼 전체(그 틱 앞뒤)를 `Traces/slowtick_<유닉스 밀리초>.trace.json` 에 저장합니다. 0 이하면 `stopSlowFrameCapture` 입니다.
         * @param frameBeginNanos 틱 본문 시작(단조 시계) — 파일에 "Slow tick" 표식으로 찍힌다
         * @param frameEndNanos 틱 본문 끝
         */
        void updateSlowFrameCapture( int32 budgetMilliseconds, uint64 frameBeginNanos, uint64 frameEndNanos );
        /** @brief 느린 틱 캡처의 저장 대기를 버리고 켜 둔 기록을 놓습니다. */
        void stopSlowFrameCapture();

        /**
         * @brief 종료 때 트레이스 저장을 준비합니다 — 타임라인 링 버퍼 기록을 켜고 기동을 첫 프레임 구간으로 엽니다. @p path 는 로그에 알릴 저장 경로입니다.
         * @details 여러 프로세스를 띄운 부모(에디터의 멀티 프로세스 재생)가 프로세스마다 경로를 주고(`-gv_traceSaveOnExit`), 모두 끝난 뒤 그 파일들을 `ProfilerTraceFile::mergeTraceJSON` 으로 합칩니다.
         */
        void startExitCapture( const AbsolutePath& path );
        /**
         * @brief 지금을 마지막 구간의 끝으로 표시하고 링 버퍼의 최근 프레임을 @p path 에 저장합니다. 결과는 로그에 남깁니다.
         * @details `startExitCapture` 의 기동 표시와 이 끝 표시로 구간이 늘 있다 — 프레임을 돌기 전에 멈춘 프로세스도 기동 사건을 저장한다.
         */
        void finishExitCapture( const AbsolutePath& path );

    private:
        /** @brief 진행 중인 긴 캡처입니다(`profile.trace record` · `-gv_profileTracePath`). */
        struct LongCapture
        {
            optional<MonotonicNanoseconds> _end; ///< 비었으면 시간 제한 없음(`finishRecording` 이 끝낸다)
            AbsolutePath                   _path;
        };

        FrameProfilerSubsystem&    _profiler;
        optional<LongCapture>      _longCapture; ///< 비었으면 진행 중이 아니다
        FrameProfilerEnableRequest _longCaptureRequest;
        PROPERTY( NoSave )
        uint32 _slowFramesUntilSave; ///< 0 이면 저장 대기 없음

        // 느린 틱 자동 캡처(`-gv_traceSlowTickMs`)
        MonotonicNanoseconds _slowCooldownEnd;
        uint64               _slowBeginNanos;
        uint64               _slowEndNanos;
        uint32               _slowSavedFileCount;
        TimelineHold         _slowTimeline;
    };
} // namespace sw
