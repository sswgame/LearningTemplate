/**
 * @file Engine.h
 * @brief 엔진 코어의 메인 루프와 서브시스템 소유권을 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/EngineFrameHooks.h"
#include "Engine/Base/QuitRequestSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/RHI/RHIInitResult.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Launch/HeadlessSubsystem.h"
#include "Engine/System/Launch/SteppedFrameEvents.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct EngineConfig;
    struct EngineDefaultAssets;
    struct EngineFrameContext;
    struct FrameViewports;
    struct ViewportTarget;

    class AssetManager;
    class AssetStreamingQueueSubsystem;
    class CameraComponent;
    class CommandLine;
    class CommandLineSubsystem;
    class CompressionCodecRegistrySubsystem;
    class ConfigSubsystem;
    class DebugKeyActionsSubsystem;
    class EventDispatcherSubsystem;
    class FontSubsystem;
    class FrameProfilerSubsystem;
    class GlobalVariableManager;
    class IEngineAudio;
    class InputSubsystem;
    class InputMap;
    class IRHIDevice;
    class MemoryBudgetSubsystem;
    class RenderTargetRegistrySubsystem;
    class RenderThread;
    class RHI;
    class RHIBackendRegistrySubsystem;
    class SceneSubsystem;
    class TaskSubsystem;
    class TypeRegistry;
    class IEngineUI;
    namespace engine
    {
        class EngineRegistrationList;
    } // namespace engine
    enum class GameStepFlow : uint8; // Core/Time/FrameClock.h

    /** @brief 이번 프레임에 활성 씬의 GameObject 를 틱하는지입니다(`Engine::update`). 맨 bool 인자는 부르는 자리에서 뜻이 안 보인다. */
    ENUM()
    enum class SceneTick : uint8
    {
        Run,   ///< 활성 씬을 틱한다
        Pause, ///< 활성 씬을 틱하지 않는다(에디터 일시정지) — 씬 델타는 0, 미리보기 씬은 제 정책대로 돈다
        Done,  ///< 앞 걸음(`advanceGameStep`)이 이 프레임의 씬 틱을 이미 끝냈다(걸음 처리기가 프레임을 닫았다) — 다시 틱하지 않고 걸음 몫(에셋 도착 · 스트리밍 · 씬 전환 · 이벤트)도 다시 돌지 않으며, 씬 델타는 돈 걸음의 합이다
    };

    /**
     * @class Engine
     * @brief 코어 매니저들을 소유하고 메인 루프(tick)를 돌립니다.
     */
    class SW_API Engine
    {
    public:
        Engine();
        ~Engine();

        Engine( const Engine& )            = delete;
        Engine& operator=( const Engine& ) = delete;

        /**
         * @brief 서브시스템(창, RHI 포함)을 초기화합니다.
         * @details @p host 는 `EngineSubsystemHost::kClient`(App · 에디터) 나 `kServer`(전용 서버) 하나입니다. `kServer` 면 기동 표의 `Client` 단계(창 · RHI · 렌더러 · 플레이어 설정)를 돌리지 않고
         *          장치 없는 오디오를 씁니다. 이 빌드에 없는 호스트면(Client 빌드의 전용 서버, Server 빌드의 클라이언트) 실패합니다.
         * @param pHostScope 호스트 범위입니다 — 코어 범위의 부모이고, 엔진의 `ModuleLoadStage` · `ModuleUnloadStage` 단계가 여기서 `ModuleLoaderSubsystem` 를 찾습니다.
         *                   범위 객체는 엔진보다 오래 살아야 합니다. 그 안의 서브시스템은 `shutdown` 이 내립니다. nullptr 이면 호스트가 내준 것이 없습니다(테스트 하네스).
         *                   이 범위가 프로세스 범위(범위 사슬의 뿌리)라, 모듈 서브시스템(`SW_MODULE_SUBSYSTEM( Process, … )`)이 여기에 모듈 이름의 자식 범위로 선다 —
         *                   그래서 쓰기 가능한 범위로 받는다. 없으면 코어 범위가 뿌리다.
         */
        [[nodiscard]] bool initialize( int32 argc, utf8* pArgv[], SubsystemHostMask host, SubsystemCollection* pHostScope );
        /**
         * @brief 매니저들을 종료하고 정리합니다.
         * @param hostScope `initialize` 에 넘긴 호스트 범위입니다. 엔진 범위(기동 · 공용)를 내린 뒤, 코어 범위보다 먼저 비웁니다(`destroyAll`).
         * @details 코어의 진단 서브시스템이 소멸하며 종료 누수 창을 닫습니다. 호스트 범위는 기동 뒤에 칸 · 부품 · 종료 순서를 키우므로(`bind`,
         *          `shutdownDependents`), 창보다 늦게 비우면 그 저장소가 "창 안에서 태어나 살아 있는 블록" 으로 보고됩니다. 호스트의 서브시스템도
         *          로거 · 이름 풀(코어)이 아직 있을 때 소멸합니다.
         */
        void shutdown( SubsystemCollection& hostScope );

        /**
         * @brief 입력 등을 시작하는 프레임의 첫 단계입니다.
         * @param deltaTime 이번 프레임의 게임 시간(배율 · 정지가 곱해진 값) — 씬 · 게임 업데이트가 흐른다.
         * @param unscaledDeltaTime 이번 프레임의 실제 경과(입력 장치의 진동 · 재연결 타이머도 이 값으로 흐른다 — 고정값이면 0.3 초 진동이 144 fps 에서 0.13 초로 끝난다)(배율 · 정지와 무관). `GameTimeScaleSubsystem::setUnscaledDeltaTime` 으로 적어
         *                             정지 메뉴 · 페이드 · 에디터 도구가 읽습니다(`GameTimeScaleSubsystem::getUnscaledDeltaTime`).
         */
        void beginFrame( GameSeconds deltaTime, RealSeconds unscaledDeltaTime );
        /**
         * @brief 게임 걸음 하나의 엔진 쪽(에셋 도착 · 스트리밍 · 씬 전환 · 이벤트 · 씬 틱)만 렌더 없이 진행합니다.
         * @details 배속이 1 을 넘는 프레임은 게임 걸음이 여러 번이다(`FrameClock::nextStep`). 마지막 걸음은 `update` 가, 그 앞 걸음은 이 함수가 맡는다.
         *          프레임에 한 번뿐인 것(입력의 눌림 · 뗌, 실제 경과)은 첫 걸음이 쓰고, `update` 의 씬 틱까지 가린다.
         * @return 걸음 처리기(`GameTimeScaleSubsystem::registerStepHandler`)가 이 걸음 뒤에서 프레임을 닫았으면 `GameStepFlow::EndFrame` 입니다 — 호스트는 남은 걸음을 버리고 `update` 를 `SceneTick::Done` 으로 부른다.
         */
        [[nodiscard]] GameStepFlow advanceGameStep( GameSeconds deltaTime );
        /**
         * @brief 씬 업데이트, RHI 제출 등을 수행합니다.
         * @param deltaTime 이번 프레임의 게임 시간(`beginFrame` 에 준 것과 같은 값)
         * @param views 호스트가 요청한 오프스크린 출력(에디터 게임 뷰 · 씬 뷰). 둘 다 비면 백버퍼에 게임 카메라로 그립니다.
         * @param sceneViewCameraProvider 씬 뷰를 그리는 호스트 카메라(에디터 카메라)를 돌려주는 델리게이트. 씬 뷰가 없으면 부르지 않습니다.
         * @param sceneTick `Pause` 면 씬 GameObject 틱을 건너뜁니다(에디터 일시정지). `Done` 도 건너뛰고 걸음 몫(에셋 도착 · 스트리밍 · 씬 전환 · 이벤트)도 돌지 않는다. 앞 걸음이 흘린 시간은 이 프레임의 씬 델타로 남는다.
         */
        void update( GameSeconds deltaTime, const FrameViewports& views, const ViewCameraProviderDelegate& sceneViewCameraProvider, SceneTick sceneTick );
        /** @brief 오프스크린 출력을 요청하지 않는 호스트(전용 서버)의 `update` 입니다 — 뷰 요청 형식(RHI 핸들)을 읽지 않는다. */
        void update( GameSeconds deltaTime, SceneTick sceneTick );
        /** @brief 입력 종료 등 프레임의 마지막 단계입니다. */
        void endFrame();

        // ----------------------------------------------------------------------
        // 도우미
        // ----------------------------------------------------------------------
        /**
         * @brief 프레임 훅 목록입니다 — 붙이는 쪽(App · 서버 · 개발 도구)이 `add` 로 훅 묶음을 붙인다. 루프는 훅이 무엇인지 모른다(자동화 시나리오 · 텔레메트리 · 개발 도구).
         * @details 기동이 어디서 멈췄든(크래시 보고 프로세스 포함) 엔진과 수명이 같다. `shutdown` 은 남은 구독을 모두 끊는다.
         */
        EngineFrameHookList& getFrameHooks() { return _frameHooks; }
        /** @brief 기동 확장을 겁니다(`initialize` 전에 — 기동 단계 범위를 채운 뒤 · 초기화 전에 한 번 부른다). 대상의 수명은 건 쪽이 엔진 종료까지 쥔다. */
        void setStartupExtension( const EngineStartupExtensionDelegate& extension ) { _startupExtension = extension; }

        /**
         * @brief 종료 요청(`QuitRequestSubsystem`)이 걸렸으면 true 입니다(호스트 · 모듈의 요청, 프레임 관찰자가 낸 종료 코드).
         * @details 창 수명은 App 이 쥐고 있으므로 여기서는 의사만 알립니다.
         */
        bool isQuitRequested() const { return _pQuitRequest != nullptr && _pQuitRequest->isRequested(); }
        /** @brief 호스트가 돌려줄 종료 코드입니다(요청이 없었으면 `Passed`). `shutdown` 직전에 읽는다(`HostLaunch::shutdownEngine`) — 요청 서브시스템이 함께 사라진다. */
        ProcessExitCode getExitCode() const { return _pQuitRequest != nullptr ? _pQuitRequest->getExitCode() : ProcessExitCode::Passed; }
        /**
         * @brief 창이 닫혀 루프가 끝났다고 알립니다(App 이 루프 뒤에 부른다). 프레임 관찰자가 종료 코드를 내면 그 코드로 정합니다
         *        (관찰자의 결과가 프로파일 세션의 종료보다 이긴다).
         */
        void onWindowClosed();
        // 셸 디버그 키 맵은 공용 범위의 서브시스템이다(`engine::getSubsystem<DebugKeyActionsSubsystem>()`) — 호스트 루프가 돌리고 리로드 단축키 · 개발 도구가 읽는다.

        // ----------------------------------------------------------------------
        // Getter (App 이 GameHostLoop 등과 연동하는 데 필요)
        // ----------------------------------------------------------------------
        ConfigSubsystem* getConfigSubsystem() const { return _pConfigSubsystem; }
        /** @brief 코어 범위의 명령줄입니다. 기동 전 · 종료 뒤에는 nullptr 입니다. */
        CommandLine* getCommandLine() const;
        RHI*         getRHI() const { return _pRHI; }
        /** @brief 렌더러 창구입니다. 렌더러를 짓지 않는 구성(전용 서버)과 렌더러를 두지 않은 기동은 nullptr 입니다. */
        IEngineRenderer* getEngineRenderer() const { return _pEngineRenderer; }
        /** @brief 렌더 스레드입니다(클라이언트 호스트 전용 — 서지 않았으면 nullptr). 다른 호스트는 `getEngineRenderer` 만 씁니다. */
        RenderThread* getRenderThread() const;
        /**
         * @brief 공용 · 기동 범위의 서브시스템 초기화 시간을 오래 걸린 것부터 "이름=ms" 로 이은 글입니다(1 ms 미만은 뺀다). 시동 요약 로그의 재료입니다.
         * @details `SubsystemCollection::getInitTimings` 를 모은 것이라 `initialize` 가 끝난 뒤에만 뜻이 있습니다.
         */
        [[nodiscard]] string describeSubsystemInitTimings() const;
        bool                 isHeadless() const { return _headlessState.isHeadless(); }
        /** @brief 헤드리스 작업(셰이더 쿠킹 · 씬 쿠킹)이 실패했는지 반환합니다. 부르는 쪽은 이것을 종료 코드로 내보냅니다. */
        bool hasCommandletFailed() const { return _headlessState._bFailed; }
        /** @brief 실패한 헤드리스 작업이 정한 종료 코드입니다(정하지 않았으면 비어 있다). */
        optional<int32> getHeadlessFailureExitCode() const { return _headlessState._failureExitCode; }
        /** @brief RHI 기동 단계의 결과입니다. 그 단계가 돌지 않았으면(헤드리스 · 앞 단계 실패) `NotStarted` 입니다. App 이 기동 실패의 종료 코드를 고를 때 읽습니다. */
        RHIInitResult getRHIInitResult() const { return _rhiInitResult; }

    private:
        /** @brief 설정 파일을 다시 읽었습니다(`ConfigSubsystem::onConfigReloaded`). 게임 설정 활성본 · 선호 수직 동기화를 다시 맞춥니다. */
        void onConfigReloaded( const hashed_string& configTypeName );
        /** @brief 프레임 관찰자에게 넘길 이번 프레임의 문맥(입력 · 렌더 스레드가 쓴 스크린샷 수 · 프레임 시간 · 활성 씬)을 만듭니다. */
        EngineFrameContext makeFrameContext() const;
        /** @brief 프레임 앞 서브시스템을 돌립니다 — 셰이더 핫 리로드, 파일 대화 상자 결과, 에셋 스트리밍 큐, 씬 전환, 이벤트, 오디오(`update` 의 첫 구간). `SceneTick::Done` 이면 걸음 몫은 뺀다. */
        void updateFrameSubsystems( SceneTick sceneTick );
        /** @brief 결정적 실행이면 걸린 에셋 일을 모두 끝냅니다 — 게임 걸음마다 부릅니다. */
        void finishDeterministicAssetJobs();
        /** @brief 게임 걸음마다 도는 서브시스템입니다(스트리밍 완료 → 씬 전환 → 이벤트). */
        void updateStepServices();
        /** @brief 활성 씬을 한 걸음 틱합니다. 그동안 에셋 로드 관찰자에게 씬 갱신 중임을 알립니다. */
        void tickActiveScene( GameSeconds deltaTime );
        /**
         * @brief 활성 씬을 틱합니다. 게임 카메라와 입력이 쓰는 게임 화면 크기를 틱 전에 적고(@p vpWidth · @p vpHeight), 미리보기 씬은 활성 씬의 정지 · 재생과 무관하게 돌립니다.
         * @details 미리보기 씬은 @p views 가 이번 프레임에 그려 달라고 한 씬만 틱합니다(`ScenePreviewTick::WhenDrawn`).
         */
        void updateScenes( GameSeconds deltaTime, const FrameViewports& views, uint32 vpWidth, uint32 vpHeight, SceneTick sceneTick );
        /** @brief 런타임 UI 를 이번 프레임의 게임 상태로 돌립니다(게임 틱 뒤 · 렌더 패킷 앞). 디버그 HUD 와 음성 자막을 먼저 넘기고, 뷰포트는 게임이 그려지는 화면으로 정합니다. */
        void updateRuntimeUI( const ViewportTarget& mainOutput, uint32 vpWidth, uint32 vpHeight );

    private:
        /**
         * @brief 코어 범위입니다 — 진단 도구 · 이름 풀 · 로거 · 명령줄(전역 변수) · 크래시 핸들러 · 콘텐츠 루트. 가장 먼저 서고 가장 나중에 사라진다.
         * @details 멤버 중 맨 앞이라 소멸도 맨 마지막이다(기동이 중간에 멈춰 `shutdown` 없이 소멸해도 위 범위가 먼저 사라진다).
         */
        SubsystemCollection _coreScope;
        /** @brief 공용 범위입니다 — 엔진 범위의 어느 것보다 오래 사는 공용 서브시스템(이벤트 · 지역화 · 디버그 도구 · 프로파일러 · 백엔드 레지스트리 …). 부모는 `_coreScope`. */
        SubsystemCollection _sharedScope;
        /** @brief 코어 범위의 명령줄 서브시스템입니다(`_coreScope` 소유 — 빌려 쓴다). */
        CommandLineSubsystem* _pCommandLineSubsystem;
        /** @brief 공용 범위의 이벤트 디스패처입니다(`_sharedScope` 소유 — 빌려 쓴다). 프레임마다 큐를 비운다. */
        EventDispatcherSubsystem* _pEventDispatcher;
        /** @brief 서브시스템 `Config` 의 설정 표입니다(`_startup` 소유 — 빌려 쓴다). App · 서버가 `getConfigSubsystem` 로 읽는다. */
        ConfigSubsystem* _pConfigSubsystem;
        /** @brief 설정 다시 읽기 알림(`ConfigSubsystem::onConfigReloaded`)의 구독입니다. 설정 표가 먼저 사라지면 무효가 된다. */
        Subscription _configReloadedSubscription;
        /** @brief 공용 범위의 디버그 키 맵입니다(`_sharedScope` 소유 — 빌려 쓴다). `shutdown` 이 단계 종료 뒤 · 해제 전에(입력 매니저가 소멸하기 전에) 맵을 놓는다. */
        DebugKeyActionsSubsystem* _pDebugKeyActions;
        /**
         * @brief 프레임 관찰자 목록입니다(대상은 소유하지 않는다). 부르는 시점은 루프가 정한다(`beginFrame` · `update` · `endFrame` · `onWindowClosed`) —
         *        종료 코드를 내면 `QuitRequestSubsystem` 에 겁니다. 텔레메트리(기동 단계 `Telemetry` 가 붙인다)와 App 의 진단 · 자동화도 여기로 붙습니다.
         */
        EngineFrameHookList            _frameHooks;
        EngineStartupExtensionDelegate _startupExtension; ///< 호스트가 건 기동 확장(`setStartupExtension`, 없으면 비었다)
        /** @brief 기동 단계 `Telemetry` 가 붙인 텔레메트리 관찰자의 구독입니다. 목록보다 뒤에 선언해 먼저 사라진다. */
        Subscription _telemetryFrameSubscription;
        /** @brief 클라이언트 호스트의 넷 세션 훅 구독입니다(`NetSessionSubsystem::makeClientHostFrameHooks`). 텔레메트리 구독처럼 `shutdown` 이 목록을 비울 때 끝난다. */
        Subscription _netFrameSubscription;

        /** @brief 헤드리스 작업의 결과입니다(서브시스템 `Headless` 가 적는다 · 크래시 보고 프로세스도 헤드리스다). */
        CommandletState _headlessState;
        /** @brief RHI 기동 단계의 결과입니다(getRHIInitResult 참고). */
        RHIInitResult _rhiInitResult;
        /** @brief 이번 프레임 씬이 흘린 시간(초)입니다. 씬을 틱하지 않은 프레임은 0 — 디버그 드로우의 지속 시간이 이 값으로 흐릅니다. */
        GameSeconds _sceneDeltaSeconds;
        uint8       _bGamePaused; ///< 이번 프레임에 게임 시간이 섰는가(`update` 가 프레임에 한 번 정한다 — 오디오와 자막이 같은 값을 본다)
        /** @brief 앞 걸음(`advanceGameStep`)이 쓴 눌림 · 뗌과 실제 경과를 `update` 의 씬 틱 뒤까지 가립니다. */
        SteppedFrameEvents _steppedFrameEvents;
        /** @brief 이번 프레임의 게임 시간입니다(`beginFrame` · `update` 가 받은 값, `update` 뒤에는 모든 걸음의 합). 프레임 관찰자 문맥의 `_deltaTime` 입니다. */
        GameSeconds _frameDeltaTime;
        /** @brief 이번 프레임의 실제 경과입니다(`beginFrame` 이 받은 값). 프레임 관찰자 문맥의 `_unscaledDeltaTime` 입니다. */
        RealSeconds _frameUnscaledDeltaTime;
        /** @brief `advanceGameStep` 이 씬에 흘린 게임 시간의 합입니다. */
        GameSeconds _steppedDeltaTime;
        /** @brief 공용 범위의 종료 요청입니다(`_sharedScope` 소유 — 빌려 쓴다). 공용 서브시스템이 내려가기 전에 `shutdown` 이 비운다. */
        QuitRequestSubsystem* _pQuitRequest;

        /** @brief 코어 범위의 메모리 태그 예산 감시입니다(`_coreScope` 소유 — 프레임 끝마다 부른다. 배포본에서는 아무 일도 하지 않는다). */
        MemoryBudgetSubsystem* _pMemoryBudget;
        /** @brief 엔진 이미지의 서브시스템 등록 목록입니다 — 단계의 공장을 돌리고, 묶은 칸의 범위를 든다(`engine::linkEngineSubsystems`). `_startup` 보다 먼저 선언해 늦게 사라진다. */
        unique_ptr<engine::EngineRegistrationList> _registrationList;
        /** @brief 엔진 범위(기동 단계)입니다 — 선언된 의존으로 위상 정렬해 초기화하고 역순으로 종료 · 소멸합니다. 부모는 `_sharedScope`. 서브시스템 객체를 소유합니다. */
        SubsystemCollection _startup;
        /** @brief 렌더러 창구입니다(`_startup` 소유 — 빌려 쓴다). 렌더러를 짓지 않는 구성과 렌더러를 두지 않은 기동은 nullptr 이고, 루프는 그것을 보고 건너뜁니다. */
        IEngineRenderer* _pEngineRenderer;
        /** @brief 서브시스템 `RHI` 의 RHI 입니다(`_startup` 소유 — 그 단계가 선 뒤부터 빌려 쓴다). 서지 않았으면(전용 서버 · 헤드리스) nullptr 입니다. */
        RHI* _pRHI;
        /** @brief 서브시스템 `Fonts` 입니다(`_startup` 소유 — 빌려 쓴다). 렌더 패킷의 캔버스가 글리프 캐시를 싣는다. */
        FontSubsystem* _pFontSubsystem;
        /** @brief 서브시스템 `UI` 입니다(`_startup` 소유 — 빌려 쓴다). 프레임마다 입력 · 갱신 · 캔버스가 돈다. */
        IEngineUI* _pEngineUI; ///< 런타임 UI 의 프레임 단계(없으면 nullptr — 전용 서버)
        /** @brief 서브시스템 `Input` 입니다(`_startup` 소유 — 빌려 쓴다). 프레임마다 입력 프레임 · 디버그 키 맵 · 관찰자 문맥이 쓴다. */
        InputSubsystem* _pInputSubsystem;
        /** @brief 오디오의 프레임 창구입니다(`_startup` 소유 — 빌려 쓴다). 오디오를 짓지 않는 구성(전용 서버)은 nullptr 입니다. */
        IEngineAudio* _pEngineAudio;
        /** @brief 서브시스템 `Scene` 의 씬 매니저입니다(`_startup` 소유 — 빌려 쓴다). 프레임마다 전환 · 틱 · 디버그 그리기 · 패킷이 쓴다. */
        SceneSubsystem* _pSceneManager;
    };
} // namespace sw
