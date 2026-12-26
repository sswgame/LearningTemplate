/**
 * @file IDevToolsModule.h
 * @brief 호스트(App · Server)의 개발 계층 창구 `IDevToolsModule` 입니다 — 개발 도구 연결(`DevToolsHostSubsystem` · 프레임 훅 · 개발 콘솔), 모듈 핫 리로드와 그 구성의 동적 적재기 · 에디터 호스트 모듈,
 *        그리고 App 의 개발 전용 몫(자동화 실행기 · 호스트 서비스 뒤 작업 · 기동 측정)을 한 묶음으로 듭니다.
 * @details 구현(`Dev/Tools/Host/DevToolsModule.cpp`)은 DevTools.dll 에만 있고 배포는 DevTools 를 짓지 않는다 — 배포 App 은 에디터 · 자동화 · 개발 콘솔 · 셸 · 기동 측정 코드를 컴파일하지 않는다.
 *          ModuleManager 는 DevTools 를 보지 않으므로(의존은 DevTools → ModuleManager) 호스트(App · Server)가 `if constexpr ( build::kShipping == false )` 한 곳에서 `createDevToolsModule` 로 만들어
 *          부팅 열(`HostLaunch::initializeHostScope`)에 넘긴다. 배포에서는 포인터가 비어 있다(`HostLaunch::findDevToolsModule` 가 배포에서 상수 nullptr) — 버려지는 갈래라 배포 링크에 `createDevToolsModule` 의 정의가 없어도 된다.
 *          CMake 는 DevTools 를 링크한 타깃에만 `SW_DEV_TOOLS_API` 를 주므로 배포 호스트는 내보내기 속성 없는 선언을 본다. 언리얼 Launch 모듈이 개발 모듈 호출을 `!UE_BUILD_SHIPPING` 안에 두는 자리다.
 *          빈 구현 파일을 두지 않는다(`docs/agents/CppStyle.md "Build configuration switches"`). 언리얼이 Developer · Editor 모듈을 배포 타깃에 링크하지 않는 것과 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/Base/Module/IServerDebugControl.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class CommandLine;
    class Engine;
    class IGameModuleLoader;
    class IHostLoop;
    class IHostModule;
    class ModuleCatalog;
    class ModuleLoaderSubsystem;
    struct ModuleResolution;
    struct ProgramModule;
    class Subscription;
    class SubsystemCollection;

    /** @brief 리로드 묶음을 시작하기 전에 부르는 델리게이트입니다(바꿀 모듈 이름들). false 면 이번 묶음을 미룬다. */
    using BeforeReloadBatchDelegate = Delegate<bool( const vector<string>& listModuleName )>;

    /** @brief 호스트 서비스가 선 뒤 한 번 하고 끝나는 작업(`IDevToolsModule::runAfterHostSubsystems`)의 결과입니다. */
    ENUM()
    enum class HostTaskResult : uint8
    {
        NotRequested, ///< 인자가 없어 실행하지 않았다(기동을 이어 간다).
        Failed,       ///< 실행했고 실패했다.
        Finished,     ///< 이 작업만 하고 끝낸다(성공).
    };

    /**
     * @class IAutomationShutdownWatch
     * @brief 시나리오 실행 뒤 프로세스 종료를 지켜보는 감시 하나입니다. 들고 있는 동안 감시하고, 놓으면(소멸) 내립니다 — 호스트가 엔진을 다 내린 뒤에 놓는다.
     * @details 배포 App 도 `unique_ptr` 로 받는 자리가 컴파일되므로 개발 전용 헤더(`Dev/Engine/Diagnostics/Automation/IAutomationRuntime.h`)가 아니라 호스트 창구와 함께 둔다.
     */
    class IAutomationShutdownWatch
    {
    public:
        virtual ~IAutomationShutdownWatch() = default;
        /** @brief 내리기 전에 고른 종료 코드 @p exitCode 에 종료 중의 판정을 얹습니다. 호스트가 엔진을 다 내린 뒤 한 번 부르고 그 값으로 끝낸다. */
        [[nodiscard]] virtual int32 resolveExitCode( int32 exitCode ) const = 0;
    };

    /**
     * @class IDevToolsModule
     * @brief 호스트의 개발 계층입니다. 파일 머리말 참고. 게임 스레드에서만 쓴다.
     */
    class IDevToolsModule
    {
    public:
        virtual ~IDevToolsModule() = default;

        /** @brief 개발 도구를 호스트 범위에 더하고 엔진 기동 확장을 겁니다. 엔진을 세우기 전에 부릅니다. */
        virtual void addToHostScope( SubsystemCollection& host, Engine& engine ) = 0;
        /** @brief 셸 액션(디버그 키: 개발 콘솔 키, 동적 모듈 구성이면 리로드 단축키도)을 이번 프레임 것으로 갱신하고 리로드 단축키를 요청으로 바꿉니다. App 이 프레임마다 부르고, Ctrl+F6 에디터는 `initializeModuleReload` 가 받은 호스트 종류가 Editor 일 때만 받는다. */
        virtual void pollShellActions( const ScopedMemoryTag& memoryScope, RealSeconds deltaTime ) = 0;
        // ---- 핫 리로드 — 정적 모듈 구성(웹 · Android 개발)의 구현은 리로드가 없다고 답한다(요청 · 갱신은 하지 않는다) ----
        /**
         * @brief 모듈 매니페스트를 읽어 @p outCatalog · @p outResolution 을 채우고 핫 리로드 매니저를 세웁니다(호스트 범위에 겁니다).
         * @param targetMask 이 호스트가 올릴 모듈 대상(`ModuleTarget` 비트)입니다.
         * @param hostKind 호스트 종류입니다. 개발 계층이 한 번 받아 두고 셸 단축키 · 개발 콘솔이 쓴다(호스트가 명령줄에서 정한 값을 이 한 자리로만 넘긴다).
         * @param pProgram 도구 프로그램(부하 봇)의 모듈입니다. 있으면 그 모듈과 의존만 남기고(`ModuleCatalog::addProgramModule`) 원본을 그대로 엽니다(`ModuleOpenMode::Direct` — 리로드 없음). App · Server 는 nullptr 입니다.
         * @return 매니페스트를 읽지 못했으면 false 입니다(기동 실패).
         */
        [[nodiscard]] virtual bool initializeModuleReload( uint8 targetMask, HostKind hostKind, const ProgramModule* pProgram, SubsystemCollection& host,
                                                           ModuleLoaderSubsystem& moduleLibraryHost, ModuleCatalog& outCatalog, ModuleResolution& outResolution ) = 0;
        /**
         * @brief 동적 모듈 구성의 게임 적재기(리로드 매니저를 쥔 `DynamicGameModuleLoader`)를 @p loop 에 만들어 줍니다. 루프가 생성자에서 부른다(`GameHostLoop( IDevToolsModule& )`).
         * @details `initializeModuleReload` 가 성공한 뒤에만 부른다. 정적 모듈 구성은 루프가 정적 적재기를 직접 들어 이 함수를 부르지 않는다. 계약을 어기면 모든 구성에서 멈춘다.
         */
        [[nodiscard]] virtual unique_ptr<IGameModuleLoader> createGameModuleLoader( IHostLoop& loop ) = 0;
        /**
         * @brief `-EnableEditor` 실행의 호스트 모듈(`EditorHostModule`)을 @p loop 에 만들어 줍니다(`initializeModuleReload` 뒤에).
         * @return 만들 수 없으면(정적 모듈 구성 · 클라이언트 부분이 없는 전용 서버) 이유를 남기고 nullptr 입니다. 기동 실패다.
         */
        [[nodiscard]] virtual unique_ptr<IHostModule> createEditorHostModule( IHostLoop& loop ) = 0;
        /** @brief 리로드 묶음을 시작하기 전의 알림을 구독합니다(서버가 서비스를 멈춘다). */
        [[nodiscard]] virtual Subscription subscribeBeforeReloadBatch( BeforeReloadBatchDelegate onBeforeBatch ) = 0;
        /** @brief 모듈 @p pModuleName 을 다음 `updateModuleReload` 에서 다시 올리게 합니다(단축키 · 개발 명령). */
        virtual void requestReload( const utf8* pModuleName ) = 0;
        /** @brief 바뀐 모듈 라이브러리를 보고 리로드를 돌립니다. 틱 직전에 부릅니다. */
        virtual void updateModuleReload( const ScopedMemoryTag& memoryScope ) = 0;

        /**
         * @brief 헤드리스로 선 호스트가 명령줄이 청한 에디터 모듈 작업(현지화 도구 · 원본 임포트 · 대조 · 에셋 참조 검사)을 차례로 돌립니다. 엔진이 선 뒤에 부릅니다.
         * @return 실패한 작업이 없으면(청한 것이 없어도) true 입니다.
         */
        [[nodiscard]] virtual bool runEditorModuleCommandlets( const CommandLine& commandLine ) = 0;
        /** @brief 엔진이 선 뒤 개발 도구의 프레임 훅을 붙입니다. */
        virtual void attachFrameHooks( Engine& engine ) = 0;
        /**
         * @brief 개발 콘솔(게임 창 콘솔과 표준 입력 채널)을 호스트 서비스 `DevConsole` 로 @p hostSubsystems 에 더합니다. 콘솔 명령은 게임이 올린 개발 명령을 부르므로 @p pGameServiceName 뒤에 선다.
         * @param hostSubsystems 부팅 열의 호스트 서비스 목록입니다(`HostLaunch::addDevConsoleHostSubsystem`).
         * @param pGameServiceName 게임 호스트 서비스의 이름입니다(프로그램 내내 사는 글).
         */
        virtual void addConsoleHostService( SubsystemCollection& hostSubsystems, const utf8* pGameServiceName ) = 0;
        /** @brief 전용 서버의 개발 조종(개발 콘솔 · 디버그 채널 · 일시정지)을 만듭니다. 지금 틱 번호는 @p tickCount 로 묻는다. */
        [[nodiscard]] virtual unique_ptr<IServerDebugControl> createServerDebugControl( const ServerTickCountDelegate& tickCount ) = 0;

        // ---- 클라이언트(App)의 개발 전용 몫 ----
        /**
         * @brief 엔진이 선 뒤 자동화 실행기(`IAutomationRuntime`)를 찾아 시작합니다. 모듈을 올리기 전에 부릅니다.
         * @return 실행기가 없는 구성이 `-scenario` · `-scenario-record` 를 받았으면 false(기동 오류)입니다 — 시나리오 없이 돌면 결과를 낼 수 없다.
         */
        [[nodiscard]] virtual bool startAutomation( const CommandLine& commandLine ) = 0;
        /** @brief 무인 시나리오를 돌리는 중인가입니다(프레임 페이싱의 자동화 상태). */
        [[nodiscard]] virtual bool isAutomationBusy() const = 0;
        /** @brief 시나리오를 돌린 실행이면 프로세스 종료 감시를 돌려줍니다(호스트가 엔진을 다 내린 뒤 놓는다). 아니면 nullptr 입니다. */
        [[nodiscard]] virtual unique_ptr<IAutomationShutdownWatch> watchAutomationShutdown() = 0;
        /**
         * @brief 호스트 서비스(게임 · 에디터 인스턴스)가 선 뒤 한 번 하고 끝나는 작업(초상화 굽기 `--render-portraits`)을 실행합니다.
         * @return 실행한 작업이 없으면 `NotRequested` 입니다. 그 밖이면 호스트는 메인 루프에 들어가지 않고 끝낸다.
         */
        [[nodiscard]] virtual HostTaskResult runAfterHostSubsystems( const CommandLine& commandLine ) = 0;

        // ---- 기동 측정 — 단계표(`PhaseTimings`)는 개발 계층을 만든 때부터 잰다 ----
        /** @brief 앞 단계 끝부터 지금까지를 @p pPhaseName 단계로 적습니다(프로그램 내내 사는 글). */
        virtual void markStartupPhase( const utf8* pPhaseName ) = 0;
        /** @brief 시동 요약 한 줄(단계별 ms · 오래 걸린 서브시스템)을 남깁니다. */
        virtual void logStartupPhases() = 0;
        /** @brief 메인 루프에 들어가는 줄(시작 시간 · 파일 연 횟수)을 남기고 첫 프레임들을 잴 기준 시각을 잡습니다. */
        virtual void onMainLoopEntered() = 0;
        /** @brief 메인 루프의 한 프레임이 끝났습니다 — 첫 프레임 몇 개의 끝난 시각을 남깁니다. */
        virtual void onFrameEnded( const ScopedMemoryTag& memoryScope ) = 0;
        /** @brief 첫 그림이 나와 주 창을 띄웠습니다 — 메인 루프에 든 뒤 걸린 시간을 남깁니다. */
        virtual void onMainWindowShown( const ScopedMemoryTag& memoryScope ) = 0;
        /** @brief 프레임 훅을 뗍니다. 개발 도구는 엔진 서비스를 빌려 쓰므로 엔진 종료 전에 부릅니다. */
        virtual void detach() = 0;
    };

    /** @brief 개발 계층을 만듭니다. 정의는 DevTools.dll 에만 있다(`Dev/Tools/Host/DevToolsModule.cpp`) — 호스트가 `build::kShipping` 이 아닌 갈래에서만 부른다. */
#if defined( SW_DEV_TOOLS_API )
    [[nodiscard]] SW_DEV_TOOLS_API unique_ptr<IDevToolsModule> createDevToolsModule();
#else // DevTools 를 링크하지 않는 배포 호스트: 버려지는 `if constexpr` 갈래만 이 선언을 보고, 거기서의 ODR 사용은 정의를 요구하지 않는다
    [[nodiscard]] unique_ptr<IDevToolsModule> createDevToolsModule();
#endif
} // namespace sw
