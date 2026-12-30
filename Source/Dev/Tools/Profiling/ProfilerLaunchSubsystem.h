/**
 * @file ProfilerLaunchSubsystem.h
 * @brief 프로파일러 출력을 실행 인자로 켜는 개발 도구입니다 — Tracy(`-gv_tracy` · `-gv_tracyMemory`), 종료 트레이스(`-gv_traceSaveOnExit`), 느린 프레임 자동 캡처(`-gv_traceSlowTickMs`),
 *        종료 때 에셋 로드 표(`-gv_assetLoadReport`). 개발 명령 `profile.trace` 도 여기서 돈다.
 * @details 계측과 외부 출력 창구(`ProfilerBackend`)는 엔진에 두고, 언제 켜고 어디에 쓸지는 개발 도구가 정한다 — 배포 호스트는 DevTools 를 링크하지 않는다
 *          (언리얼 `-tracehost` · `-trace=` 실행 인자가 Developer 쪽 트레이스 모듈에서 읽히는 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Tools/Profiling/TraceRecorder.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class FrameProfilerSubsystem;

    /**
     * @class ProfilerLaunchSubsystem
     * @brief 기동 단계 서브시스템입니다. 초기화 때 Tracy · 종료 트레이스를 켜고, 종료 때 종료 트레이스 · 에셋 로드 표를 쓰며, 프레임마다 느린 프레임을 잡습니다.
     * @details 서비스 범위(`FrameProfilerSubsystem`)가 먼저 서므로 초기화 때 프로파일러가 있고, 종료 때도 아직 있다(기동 단계가 서비스보다 먼저 내려간다).
     *          Tracy 는 기동 단계부터 기록한다 — 서비스 범위의 초기화 구간은 타임라인에 없다.
     */
    class ProfilerLaunchSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "ProfilerLaunchSubsystem", MemoryTag::EngineMisc );

        /** @brief 개발 명령 `profile.trace` 의 첫 낱말이 가리키는 하위 명령입니다. */
        ENUM()
        enum class CommandWord : uint8
        {
            Unknown,
            Save,
            Record,
            Merge,
            Switch, ///< 링 버퍼 기록을 켜고 끈다 — 켬 · 끔은 불리언 철자 표(`StringUtil::tryParseBool`)로 읽는다
        };

        /**
         * @class CommandRequests
         * @brief 켜고 끄는 콘솔 명령(`profile.trace on|off` · `gpu.timings on|off`)이 쥐는 켜기 요청입니다. 명령은 상태가 없어 이 서브시스템이 든다.
         * @details 도구 상태 칸이라 자동화 단계 사이의 되돌리기(`Subsystem::resetToolState`)가 놓는다. 앞 단계 명령이 켠 계측이 뒤 단계에 남으면 체인에서만 지는 결함이 된다.
         *          캡처(`TraceRecorder`)는 제 끝에서 놓으므로 되돌리기에 들지 않는다.
         */
        class CommandRequests final : public ToolStateSlot
        {
        public:
            /** @brief @p owner 의 도구 상태 목록에 겁니다. */
            CommandRequests( Subsystem& owner, FrameProfilerSubsystem& profiler );

            /** @brief 링 버퍼 기록을 비우고 켜거나, 누가 켰든 끕니다(에디터 Timeline 탭의 Record 와 같다). */
            void setTimelineRecording( bool bOn );
            /** @brief 계측을 켜 두거나 놓습니다. GPU 타임스탬프는 계측이 켜졌을 때만 쓴다(`GPUPassTimeline::isRecording`). */
            void setGPUTimings( bool bOn );

        private:
            void resetToStart() override;

        private:
            FrameProfilerSubsystem&     _profiler;
            TraceRecorder::TimelineHold _timeline;
            FrameProfilerEnableRequest  _gpuTimings;
        };

        /** @brief @p profiler 는 서비스 범위의 것이라 이 서브시스템보다 오래 산다. */
        explicit ProfilerLaunchSubsystem( FrameProfilerSubsystem& profiler );

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;

        /** @brief 프레임 앞 — 느린 프레임 판정의 시작 시각을 적습니다(개발 도구의 프레임 앞 훅). */
        void onFrameBegin();
        /**
         * @brief 프레임 끝 — 시간이 다 된 긴 캡처를 저장하고, 프레임 본문(프레임 앞 훅 ~ 프레임 끝 훅)이 `-gv_traceSlowTickMs` 를 넘었으면 그 앞뒤 링 버퍼를 트레이스로 저장합니다.
         * @details 전용 서버는 한 틱이 한 프레임이다.
         */
        void onFrameEnd();

        /** @brief 트레이스 기록기입니다(측정 창 · 감시 값 · 개발 명령이 쓴다). */
        TraceRecorder&       getTraceRecorder() { return _traceRecorder; }
        const TraceRecorder& getTraceRecorder() const { return _traceRecorder; }
        /** @brief 콘솔 명령이 쥐는 켜기 요청입니다. */
        CommandRequests& getCommandRequests() { return _commandRequests; }

        /**
         * @brief `profile.trace` 의 첫 낱말을 가려냅니다(순수 함수). `save` · `record` · `merge` 는 정확히 그 글자이고(대소문자 구분), 그 밖은
         *        불리언으로 읽히면 `Switch`(값은 @p outbRecordingOn), 아니면 `Unknown` 입니다. 하위 명령 철자가 불리언 철자와 겹치지 않는다.
         */
        [[nodiscard]] static CommandWord parseCommandWord( string_view word, bool& outbRecordingOn );

    private:
        TraceRecorder   _traceRecorder;
        CommandRequests _commandRequests;
        uint64          _frameBeginNanos; ///< 이번 프레임 앞 훅의 단조 시각(나노초). 첫 프레임 앞 훅 전에는 0 이다
    };
} // namespace sw
