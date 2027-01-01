/**
 * @file EditorNetPlaySessionSubsystem.h
 * @brief 에디터의 멀티 프로세스 재생을 담당합니다. 서버와 클라이언트 N 개를 자식 프로세스로 실행해 연결하고, 로그를 한곳에 모으고, Stop 할 때 트레이스를 합칩니다. ImGui 에 의존하지 않습니다.
 * @details 언리얼 PIE 의 Net Mode(Play As Listen Server, Play As Client 와 "Run Under One Process" 끔), 유니티의 Multiplayer Play Mode 에 해당한다.
 *          이미 있는 실행 파일만 쓴다. 서버는 전용이면 `Server`, 리슨 호스트이면 첫 `App` 이고, 클라이언트는 `App` 이다. 각 프로세스에 넘기는 인자는 다음과 같다.
 *
 *          | 프로세스 | 인자 |
 *          |---|---|
 *          | 서버 | `-gv_netListenPort=<포트>` (+ 트레이스면 `-gv_traceSaveOnExit=<폴더>/server.trace.json`) |
 *          | 전용 서버만 | `-gv_debugChannelPort=<TCP 포트> -gv_stateHashHistory=<kServerStateHashHistoryTicks>`, 띄운 뒤 표준 입력에 `set gv_debugChannelToken <세션마다 새 토큰>`(명령줄은 다른 사용자도 읽는다) — Inspector · Sync 탭이 이 채널로 붙는다(`getDebugChannelPort`) |
 *          | 클라이언트 | `-gv_netConnectAddress=127.0.0.1:<포트> -gv_standardInputCommands=1 -gv_stateHashHistory=<kServerStateHashHistoryTicks> -gv_framePacing=FullSpeed`(서버 틱 번호로 해시를 남기고, 포커스 없이도 전속) (+ `-gv_traceSaveOnExit=<폴더>/clientN.trace.json`) |
 *          | `App` 마다(창 배치를 켜면) | `-W=<너비> -H=<높이> -WinTile=<번째> -WinTileColumns=<열 수>` — 리슨 호스트 · 클라이언트 순서로 나란히(`makeWindowArguments`) |
 *
 *          - 로그: 프로세스마다 읽기 스레드가 줄을 모은다. `update` 가 게임 스레드에서 `[Server]`, `[Client1]` 같은 태그를 붙여 에디터 로그에 다시 쓰므로
 *            Output Log 하나에 모인다. 패널에서 출처별로 거를 수 있도록 최근 줄도 보관한다.
 *          - Stop: 모든 프로세스의 표준 입력에 `quit` 를 보내 정상 종료시키고(트레이스는 이때 쓰인다), 시한 안에 끝나지 않으면 강제 종료한다.
 *            트레이스를 켠 세션이면 남은 파일을 `ProfilerTraceFile::mergeTraceJSON` 으로 `<폴더>/merged.trace.json` 에 합친다.
 *            멈춤은 프레임을 붙잡지 않는다(`requestStop`): 끝남 기다리기는 `update` 가 프레임마다 보고(값만 읽는다), 다 끝나면 읽기 스레드 합류 · 트레이스 합치기를
 *            에디터 백그라운드 잡(`EditorNetPlayStopInput::runJob`)이 하고, 그 결과를 받은 `update` 가 마무리한다. 그동안 `isStopping` 이 참이고(감시 값 `Editor.NetPlayStopping`)
 *            새 `start` 는 거절한다. 종료 대기와 트레이스 병합은 백그라운드 잡에서 처리해 UI 프레임을 막지 않고, 기다리는 동안 워커를 점유하지 않는다
 *            (`EditorExternalToolJob` 과 같은 방식). 언리얼 PIE 가 멈춘 클라이언트 프로세스를 비동기로 거두는 것과 같다.
 *            같은 PC 이므로 단조 시계를 그대로 맞출 수 있어 정확하다. 어느 길(툴바 · Session 탭 · `netplay.stop`)로 멈춰도 합친 트레이스는
 *            `takeUnopenedMergedTrace` 가 한 번 내주고, Profiler 창의 프레임 단계(`EditorFrameStepRegistration`)가 그것을 Timeline 탭에 연다.
 *          - 사용자 프리셋(`EditorNetPlaySessionSubsystem::PresetStore`, `State/Editor/NetPlayPresets.json`)은 초기화 때 읽고, 마지막으로 고른 프리셋을 다음 세션의 구성으로 둔다.
 *          - 하나가 먼저 죽으면 `update` 가 종료 코드와 마지막 줄을 함께 경고한다.
 *          - 서버 일시정지와 한 틱 진행은 서버 표준 입력에 `pause`, `step N`, `resume` 을 보내서 처리한다(전용 서버의 Dev 명령).
 *          - 회선 조절은 그 프로세스의 표준 입력에 `net.emulation …` 을 보낸다(`sendProcessCommand`). 답 줄 가운데 `NetEmulationReport` 줄은 프로세스마다 마지막 것을 보관한다.
 *          - `NetStatsReport` 줄(`net.stats` 의 답 — Profiler 탭이 0.5 초마다 묻는다)도 프로세스마다 마지막 것을 보관한다. 이 줄은 에디터 로그 · 마지막 줄로 옮기지 않는다(Output Log 를 메운다).
 *          - 상태 해시 이력 한 줄(`state.hashline` 의 답, `StateHashHistoryReport::kReportLinePrefix`)도 같다 — Sync 탭이 클라이언트 이력을 이 길로 읽는다.
 *          - 오브젝트별 해시 한 줄(`state.objectline` 의 답, `GameObjectHashReport::kObjectReportLinePrefix`)도 같다 — `state.objects` 는 여러 줄이라 표준 입력 답으로는 거둘 수 없어 한 줄 판을 따로 둔다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"

#include "Editor/Base/Config/EditorUserFile.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlayParams.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/World/Scene/GameObjectHash.h"
#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Foundation/Network/Message/NetStatsReport.h"
#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 패널이 그리는 프로세스 하나의 상태입니다. 세션의 자식 프로세스가 들고, 패널 · 탭은 `getProcessStatus` 로 빌려 읽는다. */
    struct EditorNetPlayProcessStatus
    {
        string                  _label;
        string                  _lastLine;
        AbsolutePath            _tracePath;
        NetEmulationReport      _emulationReport{};          ///< 마지막으로 받은 `net.emulation stats` 의 답
        NetStatsReport          _statsReport{};              ///< 마지막으로 받은 `net.stats` 의 답(Profiler 탭)
        uint32                  _emulationReportCount{ 0 };  ///< 받은 보고 수 — 새 보고가 왔는지 이 값으로 본다
        uint32                  _statsReportCount{ 0 };      ///< 받은 `net.stats` 보고 수
        vector<StateHashSample> _listStateHash{};            ///< 마지막으로 받은 `state.hashline` 의 답(Sync 탭의 클라이언트 원천)
        vector<GameObjectHash>  _listObjectHash{};           ///< 마지막으로 받은 `state.objectline` 의 오브젝트별 해시(Sync 탭의 클라이언트 칸)
        uint64                  _objectHashTick{ 0 };        ///< 그 답이 단 틱
        uint32                  _stateHashReportCount{ 0 };  ///< 받은 이력 답 수 — 새 답이 왔는지 이 값으로 본다
        uint32                  _objectHashReportCount{ 0 }; ///< 받은 오브젝트 해시 답 수 — 새 답이 왔는지 이 값으로 본다
        int32                   _processID{ 0 };
        optional<int32>         _exitCode{}; ///< 거둔 프로세스의 종료 코드 — 돌고 있거나 기다리지 못했으면 없다(까닭은 `_lastLine`)
        bool                    _bRunning{ SW_FALSE };
        bool                    _bConnected{ false };     ///< 클라이언트가 서버에 연결되었다는 줄(`Net session connected to`)을 남겼고 그 뒤 서버를 잃지 않았다
        bool                    _bInServerWorld{ false }; ///< 클라이언트가 서버의 월드에 들어왔다는 줄(`Net.SessionWorldEntered`)을 남겼고 그 뒤 서버를 잃지 않았다

        /** @brief 클라이언트 프로세스의 로그 줄 id 로 접속 · 월드 칸을 옮깁니다. 다른 id 는 아무것도 바꾸지 않습니다. */
        SW_EDITOR_API void applyClientLogID( string_view logID );
        /**
         * @brief 접속했고 서버의 월드에 들어온 클라이언트이면 true 입니다(`netplay.wait`).
         * @details 접속만으로는 서버가 첫 씬을 아직 읽는 중일 수 있어, 바로 서버에 묻는 명령(`state.objects` · `scene.tree`)이 졌다.
         */
        bool isReady() const { return _bConnected && _bInServerWorld; }
    };

    /** @brief Sync 탭이 프로세스에 묻고 답을 읽는 창구입니다(세션이 구현한다 — 프로세스 없이 기다림 상태를 시험하려는 자리). */
    class IEditorNetPlayProcesses
    {
    public:
        IEditorNetPlayProcesses()                                            = default;
        virtual ~IEditorNetPlayProcesses()                                   = default;
        IEditorNetPlayProcesses( const IEditorNetPlayProcesses& )            = delete;
        IEditorNetPlayProcesses& operator=( const IEditorNetPlayProcesses& ) = delete;

        virtual bool isRunning() const = 0;
        /** @brief 프로세스 @p processIndex 의 상태입니다. 다음 갱신(`update`)까지 빌려 쓰고 들고 있지 않는다. 없는 번호면 빈 상태입니다. */
        virtual const EditorNetPlayProcessStatus& getProcessStatus( int32 processIndex ) const                  = 0;
        [[nodiscard]] virtual bool                sendProcessCommand( int32 processIndex, string_view command ) = 0;
        [[nodiscard]] virtual bool                requestObjectHashes( int32 processIndex, uint64 minTick )     = 0;
    };

    template <typename TInput, typename TResult>
    class EditorBackgroundJob;
    class EditorNetProfilerHistory;
    class EditorRemoteInspector;
    class EditorStateHashComparer;
    struct EditorNetPlayStopInput;
    struct EditorNetPlayStopResult;

    /**
     * @class EditorNetPlaySessionSubsystem
     * @brief 서버와 클라이언트 프로세스를 묶은 세션 하나입니다. `start`, 프레임마다 `update`, `stop` 순서로 씁니다. 게임(UI) 스레드에서만 호출합니다.
     * @details 확장 모듈(키트 에디터 확장)도 이 세션을 쓸 수 있도록 EditorModule 밖으로 내보낸다. Multiplayer 창 탭은 세션 대신 `MultiplayerSessionViewModel` 을 받는다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorNetPlaySessionSubsystem : public EditorSubsystem
    {
    public:
        /**
         * @class PresetStore
         * @brief 프리셋 목록과 마지막으로 고른 이름을 들고, 바꿀 때마다 `load` 로 연 파일에 씁니다.
         * @details 파일은 `State/Editor/NetPlayPresets.json` 이고 커밋하지 않는다. 바꾸는 호출은 즉시 파일을 다시 쓴다 — 에디터가 죽어도
         *          마지막으로 고른 프리셋이 남는다. 깨진 파일은 환경설정과 같은 한 경로(`EditorUserFile::quarantineCorruptFile`)로 치운다.
         */
        class SW_EDITOR_API PresetStore
        {
        public:
            /** @brief 저장 파일 이름입니다(에디터 상태 폴더 `State/Editor/`). */
            static constexpr const utf8* kFileName = "NetPlayPresets.json";

            PresetStore();

            /**
             * @brief @p filePath 를 읽고, 이 뒤로 바꾸는 호출이 쓸 파일로 기억합니다. 읽기 전의 목록은 버립니다.
             * @return 없으면 `Missing`(빈 목록). 형식이 틀렸거나 칸이 빠졌거나 이름이 비었거나 겹치거나 고른 이름이 목록에 없으면 `.corrupt` 로 치우고
             *         오류를 남긴 뒤 빈 파일을 새로 쓰고 `Recovered`(`EditorUserFile`). 깨진 파일의 일부 값을 쓰지 않는다.
             */
            [[nodiscard]] EditorUserFileResult load( const AbsolutePath& filePath );
            /**
             * @brief @p name 으로 @p playParams 를 저장하고(같은 이름이 있으면 덮는다) 그 프리셋을 고른 것으로 둔 뒤 파일을 씁니다.
             * @return 이름이 비었거나, `load` 하지 않았거나, 파일을 쓰지 못하면 false 입니다(이유는 오류로 남긴다).
             */
            [[nodiscard]] bool savePreset( string_view name, const EditorNetPlayParams& playParams );
            /** @brief @p name 을 고른 것으로 두고 파일을 씁니다. 없는 이름이거나 쓰지 못하면 false 이고 고른 것은 그대로입니다(바꾸는 호출은 모두 그렇다). */
            [[nodiscard]] bool selectPreset( string_view name );
            /** @brief @p name 을 지우고 파일을 씁니다. 고른 프리셋이었으면 고른 것도 비웁니다. 없는 이름이거나 쓰지 못하면 false 입니다. */
            [[nodiscard]] bool removePreset( string_view name );

            /** @brief 고른 프리셋의 구성입니다. 고른 것이 없으면 nullptr 입니다. */
            const EditorNetPlayParams*         findSelectedPreset() const { return findPreset( _file._selectedPresetName ); }
            const vector<EditorNetPlayPreset>& getPresets() const { return _file._listPreset; }
            const string&                      getSelectedPresetName() const { return _file._selectedPresetName; }

            /** @brief 에디터가 쓰는 저장 파일 경로입니다(에디터 상태 폴더의 `kFileName`). */
            static AbsolutePath getDefaultFilePath();

        private:
            /** @brief 이름이 비지 않고 겹치지 않으며 고른 이름이 목록에 있는지 봅니다. 아니면 첫 이유입니다. */
            [[nodiscard]] static expected<void> validateConsistent( const EditorNetPlayPresetFile& file );
            /** @brief 이름의 인덱스입니다. 없으면 `constant::InvalidIndex::kUint32` 입니다. */
            [[nodiscard]] optional<uint32> findPresetIndex( string_view name ) const;
            /** @brief @p file 을 `_filePath` 에 쓰고, 썼을 때만 지금 목록으로 들입니다 — 쓰지 못한 변경이 메모리에만 남아 파일과 어긋나지 않게 합니다. */
            [[nodiscard]] bool commitFile( EditorNetPlayPresetFile&& file );
            /** @brief 이름으로 찾습니다. 없으면 nullptr 입니다. */
            const EditorNetPlayParams* findPreset( string_view name ) const;

        private:
            EditorNetPlayPresetFile _file;
            AbsolutePath            _filePath; ///< `load` 가 연 파일. 비어 있으면 바꾸는 호출이 실패한다
        };

        REFLECT_BODY( DevReflect );
        /** @brief 패널 필터용으로 보관하는 최근 줄 수입니다. 넘으면 오래된 줄부터 버리며, 에디터 로그에는 모두 남습니다. */
        static constexpr size_t kMaxLogLine = 4000;
        /** @brief 합친 트레이스의 파일 이름입니다. */
        static constexpr const utf8* kMergedTraceFileName = "merged.trace.json";
        /** @brief 세션이 띄운 전용 서버가 남기는 틱별 상태 해시 이력의 길이입니다(`-gv_stateHashHistory`, Sync 탭이 읽는다). 60 Hz 로 1 분입니다. */
        static constexpr int32 kServerStateHashHistoryTicks = 3600;
        /**
         * @brief `updateUntil` 이 자식의 줄 · 끝남 없이 조건을 다시 보는 가장 긴 간격입니다.
         * @details 조건은 대개 자식이 낸 줄로 바뀌고 그 줄이 대기를 깨운다. 시각으로 바뀌는 조건(Profiler 의 주기 질의 `netplay.profile`)도 받으므로 상한을 둔다.
         */
        static constexpr Duration kUpdatePoll = Duration::fromMilliseconds( 50 );

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EditorNetPlaySessionSubsystem", MemoryTag::Editor );
        /** @brief 오브젝트별 해시를 묻는 개발 명령입니다(`GameObjectHash` 의 `state.objectline`). */
        static constexpr const utf8* kObjectHashCommand = "state.objectline";
        /** @brief 이른 답 뒤 다시 묻는 상한입니다 — 멈춘 서버를 따라오는 데 드는 답 수보다 넉넉하고, 끊긴 클라이언트에 끝없이 묻지 않게 한다. */
        static constexpr uint32 kMaxObjectHashRetry = 600;

        EditorNetPlaySessionSubsystem();
        ~EditorNetPlaySessionSubsystem() override;
        /** @brief 사용자 프리셋 파일을 읽고, 마지막으로 고른 프리셋이 있으면 다음 세션의 구성(`getPlayParams`)으로 둡니다. 깨진 파일은 치우고 기동은 잇습니다. */
        SubsystemInitResult initializeSubsystem() override;

        EditorNetPlaySessionSubsystem( const EditorNetPlaySessionSubsystem& )            = delete;
        EditorNetPlaySessionSubsystem& operator=( const EditorNetPlaySessionSubsystem& ) = delete;

        /**
         * @brief 프로세스들을 실행합니다. 이미 실행 중이거나 하나라도 실행하지 못하면 이미 실행한 것을 종료하고 false 를 반환합니다. 이유는 로그에 남습니다.
         * @param firstScenePath 비어 있지 않으면 모든 프로세스(서버 · 호스트 · 클라이언트)가 팩 설정의 시작 씬 대신 이 씬으로 시작합니다(`-gv_firstScene`).
         *        언리얼 PIE 의 별도 서버가 편집 중인 레벨을 여는 것에 해당한다(기억에 의존). 비우면 게임의 시작 씬이다.
         */
        [[nodiscard]] bool start( const EditorNetPlayParams& playParams, string_view firstScenePath );
        /**
         * @brief 서버 하나만 멈춘 채(`-gv_serverStartPaused=1`) 띄우고 `intent.play <파일>` 을 겁니다(되감기 · 운영에서 개발로).
         * @details 클라이언트는 없다. 서버가 틱 0 에서 멈춰 있으므로 부른 쪽이 `sendServerCommand( "step N" )` 으로 목표 틱까지 정확히 진행한다.
         *          구성은 `getPlayParams` 를 따르되 모드는 전용 서버로 고정한다. 실패하면 띄운 프로세스를 끄고 false 입니다.
         */
        [[nodiscard]] bool startReplayServer( const string& intentFilePath );
        /**
         * @brief 모든 프로세스에 정상 종료를 알리고 멈춤을 시작합니다(기다리지 않는다). 시한을 넘긴 프로세스는 강제 종료하고, 다 끝나면 읽기 스레드를 정리하고 트레이스를 합칩니다.
         * @details 끝은 `isStopping` 이 거짓이 되는 것이다 - 합친 경로는 그때 `getMergedTracePath` · `takeUnopenedMergedTrace` 로 보인다. 돌던 세션이 없으면 아무것도 하지 않는다.
         */
        void requestStop();
        /** @brief 모은 줄을 에디터 로그로 옮기고, 먼저 끝난 프로세스를 알리고, 멈추는 중이면 그 단계를 진행합니다. 프레임마다 호출합니다. */
        void update();
        /**
         * @brief @p isDone 이 true 를 돌려주거나 시한이 지날 때까지 `update` 를 돌리며 부른 스레드를 붙잡습니다.
         * @details 자동화 명령(`netplay.wait` · `netplay.stats` · `netplay.profile`)과 정상 종료가 씁니다. 시나리오는 프레임 단위라
         *          게임 스레드를 막고 기다리는 것이 의도입니다. 조건은 `update` 뒤에 보므로 마지막으로 모은 줄까지 반영합니다.
         *          읽기 스레드가 줄을 쌓거나 자식의 끝남을 적으면 바로 깨어 다시 봅니다(`_childActivity`). 그런 일이 없으면 `kUpdatePoll` 마다 봅니다.
         */
        template <typename Predicate>
        void updateUntil( Duration timeout, const Predicate& isDone )
        {
            const Deadline deadline = Deadline::after( ClockReference::realTime(), timeout );
            while ( true )
            {
                // 세대를 먼저 읽고 줄을 옮긴다 — 그 뒤에 읽기 스레드가 적은 것은 세대를 올려 아래 대기가 바로 돌아온다.
                const uint32 epoch = _childActivity.prepareWait();
                update();
                const Duration remaining = deadline.getRemaining();
                if ( isDone() || remaining <= Duration::zero() )
                {
                    _childActivity.cancelWait();
                    return;
                }
                const Duration wait = remaining < kUpdatePoll ? remaining : kUpdatePoll;
                _childActivity.commitWait( epoch, static_cast<uint32>( wait.toWaitMilliseconds() ) ); // 남은 것이 양수라 1 이상이다(0 은 무제한)
            }
        }

        /** @brief 서버(전용 서버 또는 리슨 호스트)의 표준 입력에 한 줄을 보냅니다. `pause`, `step 3`, `resume`, 개발 명령을 보낼 수 있습니다. 보냈으면 true 입니다. */
        [[nodiscard]] bool sendServerCommand( string_view command );
        /**
         * @brief 프로세스 하나(`getProcessStatus` 의 번호)의 표준 입력에 한 줄을 보냅니다. 끝났거나 번호가 없으면 false 입니다.
         * @details 클라이언트 · 리슨 호스트(`App -gv_standardInputCommands=1`)와 전용 서버(Dev)는 그 줄을 개발 명령으로 돌리고 답을 로그 줄로 남긴다.
         */
        [[nodiscard]] bool sendProcessCommand( int32 processIndex, string_view command );
        /**
         * @brief 프로세스 @p processIndex 에 오브젝트별 해시(`state.objectline`)를 묻되, @p minTick 보다 이른 답은 받지 않고 다시 묻습니다. 보냈으면 true 입니다.
         * @details 서버를 멈춘 뒤에도 클라이언트는 마지막 틱 몇 개를 더 받는다 — 첫 답을 그대로 받으면 두 쪽 틱이 달라 비교가 거절됐다(부하 걸린 기계에서 57 대 61).
         *          받아들인 답에서 `_objectHashReportCount` 가 오른다. 다시 묻기는 `kMaxObjectHashRetry` 번까지이고, 넘으면 이른 답을 넘겨 비교가 틱 차이로 실패한다.
         */
        [[nodiscard]] bool requestObjectHashes( int32 processIndex, uint64 minTick );

        bool isRunning() const { return _listChildProcess.empty() == false; }
        /** @brief `requestStop` 뒤 프로세스 거두기 · 트레이스 합치기가 아직 끝나지 않았으면 true 입니다. 이 동안 `isRunning` 은 거짓이고 `start` 는 거절한다. */
        bool isStopping() const { return _stopPhase != StopPhase::Idle; }
        /** @brief 지금 서버에 붙어 있다고 마지막으로 알린 클라이언트 수입니다. `Net session connected to` 줄이 켜고 서버를 잃은 줄(`NetSessionSubsystem.NetSessionLostServer`)이 끕니다. 프로브와 테스트가 접속 여부를 이 값으로 확인합니다. */
        int32 getConnectedClientCount() const;
        /** @brief 접속해 서버의 월드에 들어온 클라이언트 수입니다(`EditorNetPlayProcessStatus::isReady`). `netplay.wait` 가 기다립니다. */
        int32 getReadyClientCount() const;
        /** @brief 패널과 툴바가 편집하는 다음 세션의 구성입니다. `start` 는 받은 구성을 따로 복사해서 씁니다. */
        EditorNetPlayParams& getPlayParams() { return _pendingPlayParams; }
        uint16               getPort() const { return _port; }
        /** @brief 전용 서버 세션이면 서버의 디버그 채널 포트(루프백 TCP)입니다. 리슨 호스트 세션 · 멈춘 세션은 0 입니다(Inspector 탭이 붙는다). */
        uint16 getDebugChannelPort() const { return _debugChannelPort; }
        /** @brief 위 채널의 토큰입니다. 세션마다 새로 만듭니다. 채널이 없으면 비어 있습니다. 보기는 세션이 쥔 값을 가리킨다(사본을 만들지 않는다). */
        string_view getDebugChannelToken() const { return _debugChannelToken.reveal(); }
        int32       getProcessCount() const { return static_cast<int32>( _listChildProcess.size() ); }
        /** @brief 세션을 시작할 때마다 오르는 번호입니다. 세션별 기록(Profiler 탭의 시계열)이 세션이 바뀌었는지 본다 — 포트는 프리셋이 고정하면 세션마다 같다. */
        uint32 getSessionSerial() const { return _sessionSerial; }
        /** @brief 프로세스 @p processIndex 의 상태를 빌려줍니다(사본 없음 — 다음 `update` 까지 유효하다). 없는 번호면 빈 상태입니다. */
        const EditorNetPlayProcessStatus& getProcessStatus( int32 processIndex ) const;
        /** @brief 동기화 탭의 모델이 받는 창구(`IEditorNetPlayProcesses`)입니다. 세션이 그 인터페이스를 함께 상속하지 않는다(다중 상속 금지 — 린트 `cpp-style`). */
        IEditorNetPlayProcesses& getNetPlayProcesses() { return _processes; }
        /** @brief 패널 필터용 최근 줄입니다. `update` 가 채웁니다. */
        const vector<EditorNetPlayLogLine>& getLogLines() const { return _listLogLine; }
        /** @brief `getLogLines` 가 바뀔 때마다(줄을 더하거나 새 세션이 비울 때) 오르는 번호입니다. 같으면 패널이 줄을 다시 모으지 않는다. */
        uint64 getLogSerial() const { return _logSerial; }
        /** @brief 지난 `stop` 이 합친 트레이스 경로입니다. 없으면 빈 문자열입니다. */
        const string& getMergedTracePath() const { return _mergedTracePath.str(); }
        /**
         * @brief 지난 `stop` 이 합쳤고 아직 아무도 열지 않은 트레이스 경로를 한 번 내줍니다. 다음 호출부터는 빈 문자열입니다.
         * @details 멈추는 길이 셋(툴바 · Session 탭 · `netplay.stop`)이라 여는 일을 각 길에 두지 않는다 — Profiler 창의 프레임 단계가 프레임마다 이것을 묻고 연다.
         */
        [[nodiscard]] AbsolutePath takeUnopenedMergedTrace();
        /**
         * @brief 새로 띄운 에디터와 같은 자리로 되돌립니다 — 돌던 세션을 멈추고, 다음 Play 구성을 기본값으로 두고, 아직 열지 않은 합친 트레이스 · 검사기 연결 · 시계열 · 해시 비교를 버립니다.
         * @details 자동화 체인의 단계 되돌리기가 부른다. 필드를 밖에서 하나씩 되돌리면 빠지는 것이 생겼다(열지 않은 트레이스가 다음 단계의 Profiler 를 Timeline 으로 열었다).
         *          자동화의 편집기 상태 폴더는 프로세스마다 비어 있어 새 프로세스도 프리셋 없는 기본 구성이다.
         */
        void resetToFreshEditor() override;
        /** @brief 사용자 프리셋입니다. 패널이 저장 · 고르기 · 지우기를 하고, 고른 구성을 `getPlayParams` 에 복사합니다. */
        PresetStore& getPresetStore() { return _presetStore; }
        /** @brief 탭 · 개발 명령 · 감시 값이 같이 쓰는 원격 검사기입니다. 창을 닫았다 열어도 연결이 남습니다. */
        EditorRemoteInspector& getRemoteInspector() const { return *_pRemoteInspector; }
        /** @brief Profiler 탭 · `netplay.profile` 이 같이 쌓는 시계열입니다. 창을 닫았다 열어도 남습니다. */
        EditorNetProfilerHistory& getProfilerHistory() const { return *_pProfilerHistory; }
        /** @brief Sync 탭 · `netplay.sync` 가 같이 쓰는 상태 해시 비교입니다. 창을 닫았다 열어도 남습니다. */
        EditorStateHashComparer& getStateHashCompare() const { return *_pStateHashCompare; }

    private:
        /**
         * @brief 전용 서버의 명령줄 인자입니다(듣는 포트 · 디버그 채널 포트 · 상태 해시 이력, 재생이면 멈춘 채 시작, 첫 씬). 디버그 채널 토큰은 받지 않는다.
         * @details 명령줄은 같은 기계의 다른 사용자도 읽는다(Linux `/proc/<pid>/cmdline`, 프로세스 목록) — 토큰은 띄운 뒤 표준 입력으로 넘긴다(`makeDebugChannelTokenCommand`).
         */
        FUNCTION( TestCallable )
        static vector<string> makeDedicatedServerArguments( uint16 listenPort, uint16 debugChannelPort, bool bStartPaused, string_view firstSceneArgument );
        /** @brief 전용 서버의 표준 입력에 보내 디버그 채널 토큰을 넘기는 줄입니다(서버 개발 콘솔의 비밀 값 변수 쓰기 — 콘솔은 값을 기록 · 로그에 남기지 않는다). */
        [[nodiscard]] FUNCTION( TestCallable )
        static SecretText makeDebugChannelTokenCommand( string_view token );

    private:
        struct ChildProcess;

        /** @brief 멈춤의 단계입니다. */
        ENUM()
        enum class StopPhase : uint8
        {
            Idle,           ///< 멈추는 중이 아니다
            WaitingForExit, ///< `quit` 을 보냈고 프로세스가 끝나기를 프레임마다 본다(시한을 넘으면 강제 종료)
            Merging,        ///< 모두 끝났고 백그라운드 잡이 읽기 스레드 합류 · 트레이스 합치기를 한다
        };

        /** @brief 읽기 스레드 본문입니다. 파이프가 닫힐 때까지 줄을 쌓고 종료 코드를 수집합니다. */
        static void readChildOutput( ChildProcess* pChild );
        /** @brief 프로세스 하나의 쌓인 줄을 꺼내 에디터 로그 · 패널 줄로 옮깁니다(`update`). */
        void pollChildLines( ChildProcess& child, int32 processIndex );
        /**
         * @brief 멈춤 단계를 하나 진행합니다. 모두 끝났으면(또는 시한을 넘겨 강제 종료했으면) 합치기를 백그라운드 잡에 넘기고(@p placement 가 `CallingThread` 면 이 스레드에서 한다),
         *        잡의 결과가 왔으면 마무리합니다.
         */
        void advanceStop( TaskExecutionThread placement );
        /** @brief 멈춤을 끝까지 이 스레드에서 기다립니다(소멸 · 자동화 단계 되돌리기 - 다음 일이 새 세션과 같은 자리를 바란다). */
        void stopAndWait();
        /** @brief 거둔 프로세스의 남은 줄 · 종료 코드를 로그로 남기고 합친 경로를 받아 멈춤을 끝냅니다. */
        void finishStop( const AbsolutePath& mergedTracePath );
        /** @brief 프로세스 하나를 인자 목록 @p listArgument 로 띄우고 읽기 스레드를 붙입니다(셸을 거치지 않는다 — `Process::Command`). */
        [[nodiscard]] bool launchChild( const string& label, const AbsolutePath& executablePath, vector<string> listArgument, const AbsolutePath& tracePath );
        /** @brief 트레이스 폴더 안의 `<이름>.trace.json` 경로를 만듭니다. 트레이스가 꺼져 있으면 빈 문자열입니다. */
        AbsolutePath makeTracePath( const string& fileStem ) const;

    private:
        /** @class Processes @brief `IEditorNetPlayProcesses` 를 세션의 같은 이름 함수로 넘깁니다(수명은 세션과 같다). */
        class Processes final : public IEditorNetPlayProcesses
        {
        public:
            explicit Processes( EditorNetPlaySessionSubsystem& owner )
                : _owner{ owner }
            {
            }

            bool                              isRunning() const override { return _owner.isRunning(); }
            const EditorNetPlayProcessStatus& getProcessStatus( int32 processIndex ) const override { return _owner.getProcessStatus( processIndex ); }
            [[nodiscard]] bool                sendProcessCommand( int32 processIndex, string_view command ) override { return _owner.sendProcessCommand( processIndex, command ); }
            [[nodiscard]] bool                requestObjectHashes( int32 processIndex, uint64 minTick ) override { return _owner.requestObjectHashes( processIndex, minTick ); }

        private:
            EditorNetPlaySessionSubsystem& _owner;
        };

    private:
        EventCount                                                                       _childActivity; ///< 읽기 스레드가 줄 · 끝남을 적을 때 깨운다(`updateUntil` · `stopAndWait` 가 잠드는 곳). 맨 앞에 둔다 — 자식 목록보다 나중에 진다
        Processes                                                                        _processes;
        vector<unique_ptr<ChildProcess>>                                                 _listChildProcess;
        vector<unique_ptr<ChildProcess>>                                                 _listStoppingProcess; ///< `requestStop` 이 옮긴 프로세스(멈춤이 끝날 때까지 산다 - 잡이 읽기 스레드를 원시 포인터로 합류한다)
        unique_ptr<EditorBackgroundJob<EditorNetPlayStopInput, EditorNetPlayStopResult>> _pStopJob;            ///< 읽기 스레드 합류 · 트레이스 합치기 잡
        unique_ptr<EditorRemoteInspector>                                                _pRemoteInspector;
        unique_ptr<EditorNetProfilerHistory>                                             _pProfilerHistory;
        unique_ptr<EditorStateHashComparer>                                              _pStateHashCompare;
        vector<EditorNetPlayLogLine>                                                     _listLogLine;
        uint64                                                                           _logSerial; ///< `_listLogLine` 이 바뀐 수(`getLogSerial`)
        AbsolutePath                                                                     _traceFolder;
        AbsolutePath                                                                     _mergedTracePath;
        SecretText                                                                       _debugChannelToken; ///< 전용 서버의 디버그 채널 토큰(세션마다 새로). 채널이 없으면 비어 있다
        EditorNetPlayParams                                                              _activePlayParams;  ///< 실행 중인 세션의 구성
        EditorNetPlayParams                                                              _pendingPlayParams; ///< 다음 세션의 구성(`getPlayParams`)
        PresetStore                                                                      _presetStore;
        Deadline                                                                         _stopDeadline;  ///< `WaitingForExit` 의 시한(넘으면 남은 프로세스를 강제 종료한다)
        uint32                                                                           _sessionSerial; ///< `start` 마다 오른다(`getSessionSerial`)
        uint16                                                                           _port;
        uint16                                                                           _debugChannelPort; ///< 전용 서버의 디버그 채널 TCP 포트. 채널이 없으면 0
        StopPhase                                                                        _stopPhase;
        uint8                                                                            _bReplayServer        : 1; ///< `startReplayServer` 가 `start` 를 부르는 동안만 참 — 클라이언트 0 을 허용하고 서버를 멈춘 채 띄운다
        uint8                                                                            _bMergedTraceUnopened : 1; ///< `_mergedTracePath` 를 아직 `takeUnopenedMergedTrace` 가 내주지 않았다
    };
} // namespace sw::editor
