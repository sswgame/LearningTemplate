/**
 * @file ProfilerTraceFile.h
 * @brief `ProfilerTimeline` 의 사건을 Chrome Trace Event 형식(JSON)으로 바꾸고 저장합니다. `chrome://tracing` 과 Perfetto UI 가 읽습니다.
 * @details 변환은 저장하는 순간에만 합니다 — 링 버퍼를 복사해 문자열로 바꾸므로 프레임당 비용이 없습니다.
 *          구간은 완전 이벤트(`X`, 시작 · 길이 마이크로초), 스레드 · 프로세스 이름은 메타 이벤트(`M`), 프레임 경계는 인스턴트 이벤트(`i`)입니다.
 *          파일 머리말(`otherData`)에 저장 시점의 벽시계와 단조 시계 쌍 · 호스트 이름을 남겨, 프로세스마다 저장한 파일을 `mergeTraceJSON` 이
 *          한 타임라인으로 합칩니다(`profile.trace merge`). 사람이 누르지 않아도 남는 길은 셋입니다 — `bugreport`(타임라인 기록이 켜져 있으면),
 *          측정 창 전체(`-gv_profileTracePath`), 느린 틱(`-gv_traceSlowTickMs`).
 *          이 파일은 형식 변환과 쓰기만 하고 상태가 없다. 언제 모으고 끝내는지는 `TraceRecorder` 가 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Diagnostics/ProfilerTimeline.h"

#include "Foundation/Network/Connection/NetFlowLog.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DevCommandFailure;
    class AbsolutePath;
    class DevCommandReply;
    class FrameProfilerSubsystem;

    /** @brief 트레이스 파일 머리말에 들어가는 프로세스 정보입니다. */
    struct ProfilerTraceMeta
    {
        /** @brief 트레이스에 전역 인스턴트 이벤트로 찍는 표식입니다(느린 틱 · 잘림 같은 "여기를 보라"). */
        struct Marker
        {
            string _name;
            uint64 _nanos{ 0 }; ///< 단조 시계 나노초
        };

        string         _processName;
        string         _hostName;                  ///< 같은 기계에서 나온 파일끼리는 단조 시계를 그대로 맞춘다(합치기)
        int64          _wallUnixMilliseconds{ 0 }; ///< 저장 시점의 UTC 유닉스 시각 — 아래 단조 시계와 한 쌍입니다
        uint64         _monotonicNanoseconds{ 0 }; ///< 저장 시점의 단조 시계(`MonotonicClock::now` 의 count)
        int32          _processID{ 0 };
        bool           _bTruncated{ false }; ///< 긴 캡처가 예산을 넘어 뒤를 담지 못했다 — 머리말과 전역 표식으로 알린다
        vector<Marker> _listMarker;          ///< 전역 인스턴트로 찍을 표식(쓰기 전용 — 읽을 때는 비어 있다)
        /**
         * @brief 네트워크 메시지 흐름(쓰기 전용 — 읽을 때는 비어 있다). "Net messages" 줄에 짧은 구간과 흐름 이벤트(`s` · `f`)로 씁니다.
         * @details 파일로 저장하는 길(`writeTraceFile`)이 저장하는 사건의 시간 구간으로 `NetFlowLog::collect` 를 불러 채운다.
         *          합친 트레이스(`mergeTraceJSON`)에서 보낸 프로세스와 받은 프로세스의 같은 id 가 화살표로 이어진다.
         */
        vector<NetFlowEvent> _listFlow;

        /** @brief 지금 이 프로세스의 머리말(호스트 · pid · 시계 쌍)입니다. @p processName 은 `ProfilerTraceFile::getProcessName` 이고 에디터 패널만 `Editor` 다. */
        SW_DEV_TOOLS_API static ProfilerTraceMeta makeCurrent( string_view processName );
    };

    /** @brief 불러온 트레이스 파일입니다 — 스레드마다 사건(시작 시각 순 · 깊이는 겹침으로 다시 계산), 구간 이름 표, 프레임 경계입니다. */
    struct ProfilerLoadedTrace
    {
        ProfilerTraceMeta              _meta;
        vector<ProfilerTimelineThread> _listThread;
        vector<string>                 _listSlotName; ///< 사건의 `_slot` 이 이 표의 번호다(이름마다 하나)
        vector<uint64>                 _listFrameBegin;
        uint64                         _beginNanos{ 0 }; ///< 가장 이른 사건 시작
        uint64                         _endNanos{ 0 };   ///< 가장 늦은 사건 끝
        string                         _sourcePath;
    };

    /**
     * @class ProfilerTraceFile
     * @brief 타임라인 사건 → Trace Event JSON 변환기와 저장 창구입니다(전부 static, 상태 없음).
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API ProfilerTraceFile
    {
    public:
        /** @brief 합칠 트레이스 하나입니다 — 파일 내용과(비면 머리말의 프로세스 이름을 쓰는) 줄 묶음 이름입니다. */
        struct MergeInput
        {
            string _json;
            string _label;
        };

        /** @brief 합친 트레이스입니다(`ProfilerTraceFile::mergeTraceJSON`). */
        struct Merged
        {
            string _json;
            size_t _eventCount{ 0 };
        };

        REFLECT_BODY( DevReflect );
        /** @brief 기본 파일 확장자입니다. 값은 배포 빌드에도 보이는 `ProfilerTimeline::kTraceFileExtension` 하나다(이 형식은 배포에서 빠진다). */
        static constexpr const utf8* kFileExtension = ProfilerTimeline::kTraceFileExtension;

        /**
         * @brief 트레이스 머리말에 적는 이 프로세스의 이름입니다(전용 서버 `Server`, 그 밖 `App`).
         * @details 합치기(`mergeTraceJSON`)가 이 이름을 줄 묶음 이름으로 쓴다. 저장 길마다 이름을 따로 적으면 서버 · 클라이언트 파일이 같은 이름으로 보여, 모든 저장 길이 이 함수를 쓰고 에디터 패널만 `Editor` 로 덮는다.
         */
        [[nodiscard]] static const utf8* getProcessName();

        /**
         * @brief 모은 스레드 사건을 Trace Event JSON 문자열로 바꿉니다(순수 함수).
         * @param listThread 스레드마다 사건(`ProfilerTimeline::collectRecentFrames` 결과)
         * @param listFrameBegin 프레임 시작 시각(나노초) 목록
         * @param listSlotName 슬롯 번호로 찾는 구간 이름. 범위 밖이거나 빈 이름이면 `slot <번호>` 로 냅니다
         * @param meta 프로세스 이름 · 시계 쌍
         * @return JSON 문자열. 시각은 마이크로초(소수 셋째 자리까지)이고 단조 시계 값을 그대로 씁니다.
         */
        static string makeTraceJSON( const vector<ProfilerTimelineThread>& listThread, const vector<uint64>& listFrameBegin,
                                     const vector<string>& listSlotName, const ProfilerTraceMeta& meta );

        /**
         * @brief 프로세스마다 저장한 트레이스 여럿을 한 타임라인으로 합칩니다(순수 함수).
         * @details 시간 맞추기: 머리말의 호스트 이름이 첫 파일과 같으면 단조 시계를 나눠 쓰므로 그대로 두고(정확), 다르면 벽시계와 단조 시계 쌍으로
         *          옮깁니다(두 기계의 시계 차이만큼 틀린다 — 줄 묶음 이름에 적는다). 머리말이 없는 파일(다른 도구)은 옮기지 않습니다.
         *          프로세스마다 줄 묶음(`pid`)이 하나이고 겹치면 새 번호를 줍니다. 사건은 `ts` · `pid` 만 바꾸고 나머지(흐름 이벤트 `s` · `t` · `f` 의
         *          `id` 포함)는 그대로 옮겨, 양쪽에 같은 메시지 id 가 있으면 뷰어가 프로세스 사이 화살표를 그립니다.
         * @return 합친 Trace Event JSON(머리말 `otherData.sources` 에 파일마다 맞춘 방법 · 옮긴 양)과 사건 수. 입력이 둘 미만이거나 읽히지 않거나 사건이 없으면 그 까닭
         */
        [[nodiscard]] static expected<Merged> mergeTraceJSON( const vector<MergeInput>& listInput );
        /** @brief 파일을 읽어 `parseTraceJSON` 으로 해석합니다(`_sourcePath` 에 경로). */
        [[nodiscard]] static expected<ProfilerLoadedTrace> loadTraceFile( const AbsolutePath& path );
        /** @brief 기본 저장 폴더(`<바이너리>/Traces`)에서 가장 최근 `.trace.json` 의 경로입니다. 없으면 빈 글. */
        static AbsolutePath findLatestTraceFile();

        /** @brief 기본 저장 경로 `<실행 산출물>/Traces/<접두어>_<유닉스 밀리초>.trace.json` 입니다(`ProcessRoots::_output`). */
        [[nodiscard]] static AbsolutePath makeDefaultPath( string_view prefix, int64 wallUnixMilliseconds );
        /**
         * @brief 모은 사건을 @p profiler 의 구간 이름 · 그 시간 구간의 네트워크 흐름과 함께 @p path 에 씁니다.
         * @return 쓴 경로와 사건 · 스레드 수 요약. 쓰지 못하면 까닭을 담은 실패
         */
        [[nodiscard]] static expected<DevCommandReply, DevCommandFailure> writeTraceFile( const FrameProfilerSubsystem& profiler, const AbsolutePath& path, const vector<ProfilerTimelineThread>& listThread,
                                                                                          const vector<uint64>& listFrameBegin, const ProfilerTraceMeta& meta );
        /**
         * @brief 링 버퍼의 최근 @p frameCount 프레임을 모아 @p meta 머리말로 @p path 에 저장합니다.
         * @param path 비면 `makeDefaultPath( "trace", … )`
         * @return 쓴 경로와 사건 · 스레드 수 요약. 기록된 프레임이 둘 미만이거나(타임라인 기록이 꺼져 있었다) 쓰지 못하면 까닭을 담은 실패
         */
        [[nodiscard]] static expected<DevCommandReply, DevCommandFailure> saveRecentFrames( const FrameProfilerSubsystem& profiler, uint32 frameCount, const AbsolutePath& path,
                                                                                            const ProfilerTraceMeta& meta );

    private:
        /**
         * @brief Trace Event JSON(이 파일이 낸 것, 또는 완전 이벤트 `X` 와 스레드 이름 메타를 가진 다른 도구의 것)을 읽습니다.
         * @details 시각은 마이크로초 → 나노초. 같은 (pid, tid) 는 한 스레드이고, 스레드 줄 이름은 `thread_name` 메타입니다(없으면 `tid <번호>`).
         *          깊이는 시작 시각 순으로 겹침을 세어 다시 계산합니다(파일에 깊이가 없다). 구간 이름은 같은 글이면 같은 번호입니다.
         * @return 읽은 트레이스. 사건이 하나도 없거나 형식이 틀리면 그 이유.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static expected<ProfilerLoadedTrace> parseTraceJSON( string_view json );
    };
} // namespace sw
