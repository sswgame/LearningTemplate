/**
 * @file DevToolsHostSubsystem.h
 * @brief 개발 도구 단위(`DevTools` — 배포 빌드는 짓지 않는다)가 엔진에 붙는 자리입니다: 기동 단계에 서브시스템을 더하고, 프레임마다 그것을 돌립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CoreFwd.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Engine/World/Replay/ReplayRawInputTrack.h"
#include "Dev/Tools/Profiling/FrameHitchInjection.h"
#include "Dev/Tools/Profiling/Memory/SceneLoadLeakCheck.h"

#include "Engine/Base/Frame/EngineFrameHooks.h"
#include "Engine/Base/Module/IDevToolsModule.h"

namespace sw
{
    class ContentFolderWatcher; // NOLINT(cppcoreguidelines-virtual-class-destructor): 정의는 final 이다 — 검사가 앞 선언에서는 final 을 보지 못한다
    class DevConsoleHost;
    class DevFeatureRegistrySubsystem;
    class FileReadDiagnostics;
    class FileChangeWatcher;
    class IDevToolsClientSubsystem;
    class InputSubsystem;

    /**
     * @class DevToolsHostSubsystem
     * @brief 호스트(App · Server)가 자기 범위에 두는 개발 도구의 진입점입니다. 엔진은 이것을 모르고 두 확장점으로만 만난다.
     * @details 엔진 확장점은 상속하지 않고 델리게이트로 붙는다 —
     *          - 기동 확장(`EngineStartupExtensionDelegate`): 셰이더 라이브 리로드(`ShaderHotReloadSubsystem`, 렌더러가 있을 때)와 설정 파일 리로드(`ConfigHotReloadSubsystem`), 디버그 HUD(`DebugHUDSubsystem`, UI 가 있을 때)를 기동 단계 범위에 더한다.
     *          - 파일 읽기 관찰자(`FileReadDiagnostics`): 만들 때 걸어 기동 첫 읽기부터 디스크 흉내 · 읽기 기록을 한다(호스트 범위 수명).
     *          - 누수 기준선 질의(`gv_leakWindowFullStacks` — `MemoryProfiler::registerLeakBaselineDetailQuery`): 만들 때 걸어 기동 기준선 창의 기록 수준을 답한다.
     *          - 프레임 훅(`EngineFrameHooks`): 씬 틱 뒤에 HUD 를 돌리고, 프레임 끝에 셰이더 재컴파일을 돌리고(Debug) 강제 리로드 단축키를 읽고, 설정 파일 변화를 반영한다.
     *          호스트 범위가 소유하고 엔진 서비스 칸이 없어 개발 명령은 `ISubsystemLocator::getSubsystemFrom<DevToolsHostSubsystem>( engine::EngineScopeUtil::getEngineSubsystems() )` 으로 찾는다(이 계층이 있어야 명령이 등록되므로 없으면 멈춘다).
     *          언리얼의 개발 모듈(HotReload · DirectoryWatcher · ShaderCompiler 의 재컴파일)이 엔진 바깥에서 엔진 확장점에 붙는 모양과 같다. 게임 스레드에서만 쓴다.
     */
    class SW_DEV_TOOLS_API DevToolsHostSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "DevTools", MemoryTag::EngineMisc );

        /** @brief @p fileWatch 는 호스트 개발 계층의 파일 감시 창구입니다(이것보다 오래 산다). */
        explicit DevToolsHostSubsystem( FileChangeWatcher& fileWatch );
        ~DevToolsHostSubsystem() override;
        DevToolsHostSubsystem( const DevToolsHostSubsystem& )            = delete;
        DevToolsHostSubsystem& operator=( const DevToolsHostSubsystem& ) = delete;

        /**
         * @brief 게임 창 개발 콘솔과 표준 입력 명령 채널을 세웁니다(App 이 호스트 서브시스템 `DevConsole` 자리에서 부른다). @p hostType 가 Editor 면 입력은 받지 않고 시작 명령만 돌린다.
         * @details 이후 프레임마다 관찰자 훅이 돌린다 — 프레임 앞에 시작 명령, 씬 틱 뒤에 콘솔 키, 프레임 끝에 표준 입력(종료 낱말이면 종료 코드 0 — 같은 프레임에 먼저 낸 코드가 있으면 그것).
         */
        void startConsole( HostType hostType );
        /** @brief 콘솔을 내립니다(입력 관리자 · UI 보다 먼저 — 엔진 종료 전). 세우지 않았으면 아무것도 하지 않습니다. */
        void stopConsole();

        /** @brief 정적 등록으로 걸린 클라이언트 전용 부분입니다. 그 소스를 짓지 않는 전용 서버는 nullptr 입니다. 등록 칸을 읽는 곳은 여기 하나다. */
        [[nodiscard]] IDevToolsClientSubsystem* findClientSubsystem() const;

        /** @brief 콘텐츠 폴더 감시 창구입니다 — 호스트가 범위에 `IDirectoryWatcher` 로 건다(기능 · 게임의 데이터 다시 읽기가 찾는다). */
        ContentFolderWatcher& getContentFolderWatcher() { return *_pContentFolderWatcher; }

        /** @brief 엔진 초기화에 넘길 기동 확장입니다(`Engine::setStartupExtension`). */
        EngineStartupExtensionDelegate makeStartupExtension();
        /** @brief 엔진이 선 뒤 붙일 프레임 훅(프레임 앞 · 씬 틱 뒤 · 프레임 끝)입니다(`EngineFrameHookList::add`). */
        EngineFrameHooks makeFrameHooks();
        /** @brief 엔진이 선 뒤 개발 기능 DLL 의 기능을 붙이게 합니다(`DevFeatureRegistrySubsystem::setEngineRunning`). 등록부가 없으면 오류를 남기고 붙이지 않는다. */
        void attachDevFeatures();
        /** @brief 엔진을 내리기 전에 개발 기능을 모두 풉니다. 되돌릴 일이 살아 있는 엔진 서비스를 본다. */
        void detachDevFeatures();

        /** @brief 개발 명령 `profile.stall` 이 거는 프레임 지연입니다(씬 틱 뒤에 소비한다). */
        FrameHitchInjection& getFrameHitchInjection() { return _frameHitchInjection; }
        /** @brief 개발 명령 `scene.leakcurve` 가 시작하는 씬 로드 누수 검사입니다(프레임 끝마다 진행한다). */
        SceneLoadLeakCheck& getSceneLoadLeakCheck() { return _sceneLoadLeakCheck; }

        /**
         * @brief 세션 입력 기록(버그 리포트가 담는 것)을 시작합니다. 있던 기록은 지웁니다. 프레임 끝마다 그 프레임의 `beginFrame` 이 적용한 이벤트를 담고 @p maxFrameCount 를 채우면 스스로 멈춥니다.
         * @details 언리얼 `DemoRec` 처럼 늘 도는 녹화가 아니라 사람이 켜고 끄는 고정 용량 기록이다. 개발 명령 `bugreport.input.start` 가 부른다.
         *          입력 관리자가 아니라 여기에 두는 까닭: 기록 형식(`.swreplay`)은 입력(3 층)보다 위인 Engine/World/Replay(6 층)에 있고, 이 기록은 개발 도구만 쓴다.
         */
        void startSessionInputRecording( uint32 maxFrameCount ) { _sessionInput.startRecording( maxFrameCount ); }
        /** @brief 세션 입력 기록을 멈춥니다. 담은 프레임은 다음 시작까지 남습니다(버그 리포트가 읽는다). */
        void stopSessionInputRecording() { _sessionInput.stopRecording(); }
        /**
         * @brief @p filePath(.swreplay)의 원시 입력 트랙을 세션 입력 기록으로 읽어 @p input 에 배타 가상 입력으로 붙입니다(앞 재생은 끝낸다).
         * @details 끝 프레임을 낸 프레임의 끝에서 스스로 떼고, 덮었던 원천(시나리오)이 다시 낸다. 다른 원천에 덮인 동안에는 떼지 않는다(떼면 위도 함께 떨어진다).
         * @return 읽지 못하면 false 이고 붙이지 않습니다(있던 기록은 그대로).
         */
        [[nodiscard]] bool playSessionInput( InputSubsystem& input, const AbsolutePath& filePath );
        /** @brief 세션 입력 기록입니다(읽기 전용). */
        const ReplayRawInputTrack& getSessionInput() const { return _sessionInput; }

    private:
        /** @brief 세션 입력 기록 · 재생의 한 프레임입니다(`onFrameEnd`). 입력 장치처럼 실제 경과로 적는다(정지 · 배율 동안에도 입력 간격이 맞게). */
        void updateSessionInput( InputSubsystem& input, RealSeconds deltaTime );

        void            onFrameBegin( const EngineFrameContext& context );
        void            onAfterSceneTick( const EngineFrameContext& context );
        EngineFrameExit onFrameEnd( const EngineFrameContext& context );
        /** @brief 루프가 끝났습니다 — `-memory-export` 스냅숏을 씁니다(`MemoryExportSubsystem::exportOnLoopEnd`). 종료 코드는 정하지 않는다. */
        EngineFrameExit onWindowClosed( const EngineFrameContext& context );
        /** @brief 기동 확장 — 엔진이 기동 단계 범위를 채운 뒤 · 초기화 전에 부른다(`makeStartupExtension`). */
        void addStartupSubsystems( SubsystemCollection& startup );

    private:
        FileChangeWatcher&               _fileWatch;
        unique_ptr<DevConsoleHost>       _pConsole; ///< `startConsole` 이 세운 콘솔(App 만 — 서버는 자기 명령 채널이 있다)
        unique_ptr<ContentFolderWatcher> _pContentFolderWatcher;
        unique_ptr<FileReadDiagnostics>  _pFileReadDiagnostics;    ///< 파일 읽기 관찰자(디스크 흉내 · 읽기 기록) — 만들 때 걸고 소멸할 때 뗀다
        Subscription                     _leakBaselineDetailQuery; ///< 누수 기준선 창의 기록 수준 질의(이 객체와 함께 걷힌다)
        FrameHitchInjection              _frameHitchInjection;     ///< `profile.stall` 이 건 지연(`onAfterSceneTick` 이 소비한다)
        uint32                           _sessionInputBeginFrame;  ///< 마지막으로 담은 `InputSubsystem::getBeginFrameCount`(같은 프레임을 두 번 담지 않게)
        SceneLoadLeakCheck               _sceneLoadLeakCheck;      ///< `scene.leakcurve` 가 시작한 측정(`onFrameEnd` 가 진행한다)
        ReplayRawInputTrack              _sessionInput;            ///< 버그 리포트용 세션 입력 기록(`startSessionInputRecording`, 고정 용량)
        Subscription                     _sessionInputPlayback;    ///< 세션 입력 기록 재생의 붙임(`playSessionInput`). 입력 관리자가 먼저 사라지면 무효가 된다
        DevFeatureRegistrySubsystem*     _pDevFeatures;            ///< `attachDevFeatures` 가 찾은 프로세스 범위 등록부(빌려 쓴다). 엔진이 선 뒤 붙이고 내리기 전에 푼다
    };
} // namespace sw
