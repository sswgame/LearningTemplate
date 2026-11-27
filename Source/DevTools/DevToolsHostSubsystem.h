/**
 * @file DevToolsHostSubsystem.h
 * @brief 개발 도구 단위(`DevTools` — 배포 빌드는 짓지 않는다)가 엔진에 붙는 자리입니다: 기동 단계에 서브시스템을 더하고, 프레임마다 그것을 돌립니다.
 */
#pragma once
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "DevTools/DevToolsAPI.h"
#include "DevTools/Profiling/FrameHitchInjection.h"

#include "Engine/EngineFrameHooks.h"

namespace sw
{
    class ContentFolderWatchService;
    class DevConsoleHost;
    class FileReadDiagnostics;
    class FileWatchService;

    /**
     * @class DevToolsHostSubsystem
     * @brief 호스트(App · Server)가 자기 범위에 두는 개발 도구의 진입점입니다. 엔진은 이것을 모르고 두 확장점으로만 만난다.
     * @details 엔진 확장점은 상속하지 않고 델리게이트로 붙는다 —
     *          - 기동 확장(`EngineStartupExtensionDelegate`): 셰이더 라이브 리로드(`ShaderHotReloadSubsystem`, 렌더러가 있을 때)와 설정 파일 리로드(`ConfigHotReloadSubsystem`), 디버그 HUD(`DebugHUDSubsystem`, UI 가 있을 때)를 기동 단계 범위에 더한다.
     *          - 파일 읽기 관찰자(`FileReadDiagnostics`): 만들 때 걸어 기동 첫 읽기부터 디스크 흉내 · 읽기 기록을 한다(호스트 범위 수명).
     *          - 누수 기준선 질의(`gv_leakWindowFullStacks` — `MemoryProfiler::bindLeakBaselineDetailQuery`): 만들 때 걸어 기동 기준선 창의 기록 수준을 답한다.
     *          - 프레임 훅(`EngineFrameHooks`): 씬 틱 뒤에 HUD 를 돌리고, 프레임 끝에 셰이더 재컴파일을 돌리고(Debug) 강제 리로드 단축키를 읽고, 설정 파일 변화를 반영한다.
     *          언리얼의 개발 모듈(HotReload · DirectoryWatcher · ShaderCompiler 의 재컴파일)이 엔진 바깥에서 엔진 확장점에 붙는 모양과 같다. 게임 스레드에서만 쓴다.
     */
    class SW_DEVTOOLS_API DevToolsHostSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        static constexpr const utf8* kSubsystemName = "DevTools";

        /** @brief @p fileWatch 는 호스트 개발 계층의 파일 감시 창구입니다(이것보다 오래 산다). */
        explicit DevToolsHostSubsystem( FileWatchService& fileWatch );
        ~DevToolsHostSubsystem() override;
        DevToolsHostSubsystem( const DevToolsHostSubsystem& )            = delete;
        DevToolsHostSubsystem& operator=( const DevToolsHostSubsystem& ) = delete;

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /**
         * @brief 게임 창 개발 콘솔과 표준 입력 명령 채널을 세웁니다(App 이 호스트 서브시스템 `DevConsole` 자리에서 부른다). @p bEnableEditor 면 입력은 받지 않고 시작 명령만 돌린다.
         * @details 이후 프레임마다 관찰자 훅이 돌린다 — 프레임 앞에 시작 명령, 씬 틱 뒤에 콘솔 키, 프레임 끝에 표준 입력(종료 낱말이면 종료 코드 0).
         */
        void startConsole( bool bEnableEditor );
        /** @brief 콘솔을 내립니다(입력 관리자 · UI 보다 먼저 — 엔진 종료 전). 세우지 않았으면 아무것도 하지 않습니다. */
        void stopConsole();

        /** @brief 콘텐츠 폴더 감시 창구입니다 — 호스트가 범위에 `IContentFolderWatch` 로 건다(기능 · 게임의 데이터 다시 읽기가 찾는다). */
        ContentFolderWatchService& getContentFolderWatch() { return *_pContentFolderWatch; }

        /** @brief 기동 확장 — 엔진이 기동 단계 범위를 채운 뒤 · 초기화 전에 부른다(`makeStartupExtension`). */
        void addStartupSubsystems( SubsystemCollection& startup );
        /** @brief 엔진 초기화에 넘길 기동 확장입니다(`Engine::setStartupExtension`). */
        EngineStartupExtensionDelegate makeStartupExtension();
        /** @brief 엔진이 선 뒤 붙일 프레임 훅(프레임 앞 · 씬 틱 뒤 · 프레임 끝)입니다(`EngineFrameHookList::add`). */
        EngineFrameHooks makeFrameHooks();

        /** @brief 개발 명령 `profile.stall` 이 거는 프레임 지연입니다(씬 틱 뒤에 소비한다). */
        FrameHitchInjection& getFrameHitchInjection() { return _frameHitchInjection; }

    private:
        void            onFrameBegin( const EngineFrameContext& context );
        void            onAfterSceneTick( const EngineFrameContext& context );
        EngineFrameExit onFrameEnd( const EngineFrameContext& context );
        /** @brief 루프가 끝났습니다 — `-memory-export` 스냅숏을 씁니다(`MemoryExportSubsystem::exportOnLoopEnd`). 종료 코드는 정하지 않는다. */
        EngineFrameExit onWindowClosed( const EngineFrameContext& context );

    public:
    private:
        FileWatchService&                                   _fileWatch;
        unique_ptr<DevConsoleHost>                          _pConsole; ///< `startConsole` 이 세운 콘솔(App 만 — 서버는 자기 명령 채널이 있다)
        unique_ptr<ContentFolderWatchService>               _pContentFolderWatch;
        unique_ptr<FileReadDiagnostics>                     _pFileReadDiagnostics;    ///< 파일 읽기 관찰자(디스크 흉내 · 읽기 기록) — 만들 때 걸고 소멸할 때 뗀다
        MemoryProfiler::LeakBaselineDetailQuerySubscription _leakBaselineDetailQuery; ///< 누수 기준선 창의 기록 수준 질의(이 객체와 함께 걷힌다)
        FrameHitchInjection                                 _frameHitchInjection;     ///< `profile.stall` 이 건 지연(`onAfterSceneTick` 이 소비한다)
    };
} // namespace sw
