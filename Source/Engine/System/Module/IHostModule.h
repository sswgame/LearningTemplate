/**
 * @file IHostModule.h
 * @brief 게임 호스트 루프에 끼는 호스트 모듈(App 의 에디터)의 창구 `IHostModule` 과, 호스트 모듈 · 자동화 실행기가 보는 루프 `IHostLoop` 입니다.
 *        모듈을 내리는 범위 `ModuleScope` · 까닭 `FlushReason` 과 한 프레임 동안 고정하는 상태 `ModuleFrameState` 도 여기 둔다.
 * @details 구현은 에디터 하나(`Dev/Tools/Host/Client/EditorHostModule`)이고 DevTools 에만 있다. 루프(`Host/ModuleManager/GameHostLoop`)가 DevTools 를 보지 않고,
 *          DevTools(Engine.Dev 칸)는 층 격자상 Host 칸 헤더를 볼 수 없어 두 창구를 Engine 에 둔다(의존 뒤집기).
 *          호스트 모듈이 없는 루프(배포 App · 전용 서버 · 에디터를 켜지 않은 개발 실행)는 기본 답(게임이 늘 돌고 월드는 루프가 켠다)을 쓴다.
 *          모듈 적재 방식(`IGameModuleLoader`)과 따로 둔 것은 언리얼 `FEngineLoop` 가 엔진(`UEditorEngine`)을 들고 적재는 `FModuleManager` 가 하는 자리라서다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct FrameViewports;
    struct ModuleResolution;
    struct NativeWindowEvent;

    class CameraComponent;
    class DynamicLibraryView;
    class GenericWindow;
    class ISubsystemLocator;
    class ModuleCatalog;
    class RHI;
    class SubsystemCollection;

    /** @brief 모듈 인스턴스를 종료할 범위입니다. `Host` 는 호스트 모듈(App 의 에디터)이고, 그것이 없는 루프에서는 종료할 것이 없습니다. */
    ENUM()
    enum class ModuleScope : uint8
    {
        Host,
        Game,
        Both
    };

    /** @brief 모듈을 내리기 전에 워커를 비우는 까닭입니다. 비우기가 시한을 넘겼을 때 리로드 그래프를 막을지가 이것으로 갈립니다. */
    ENUM()
    enum class FlushReason : uint8
    {
        Reload,      ///< 모듈 리로드 앞 — 시한을 넘기면 그래프를 막는다(옛 라이브러리를 내리면 도는 태스크가 해제된 코드를 탄다)
        BackendSwap, ///< RHI 백엔드 교체 앞 — 같은 라이브러리로 다시 세우지만 리로드와 같이 막는다
        Restart,     ///< 게임 재시작 앞(`restartGame`) — 라이브러리를 내리지 않으니 시한을 넘겨도 그래프를 막지 않는다
        Shutdown,    ///< 종료 앞 — 다시 설 리로드가 없으니 남은 태스크만 알린다
    };

    /**
     * @brief 한 프레임 동안 고정되는 호스트 ↔ 모듈 상태입니다.
     * @details 에디터 상태는 DLL 경계를 넘는 함수 포인터 호출로만 알 수 있다. 고정 스텝마다 다시 묻지 않고 한 번 고정해,
     *          프레임 안의 모든 단계가 같은 답을 보게 한다. 필드는 값이 만들어지는 곳에서 채운다. 게임플레이 활성 여부는
     *          beginFrame(게임 업데이트 전)에서, 씬 틱 여부는 호스트 모듈의 UI 프레임(에디터가 이번 프레임 입력을 처리한 뒤)에서
     *          채운다. 순서를 바꾸면 에디터의 Step 한 번이 틱 없이 소비된다.
     */
    struct ModuleFrameState
    {
        /** @brief 이번 프레임에 게임 모듈의 update/fixedUpdate 를 돌려야 하면 1 입니다. */
        uint8 _bGameplayActive : 1;
        /** @brief 이번 프레임에 씬 GameObject 를 틱해야 하면 1 입니다. */
        uint8 _bTickScene : 1;
        /**
         * @brief 에디터가 이번 프레임에 다시 그릴 까닭이 하나도 없으면 1 입니다(`EditorAPI::getRedrawReasons` 가 0). 에디터가 없으면 0 입니다.
         * @details 앱 루프의 페이싱(`FramePacingState::EditorIdle`)이 읽는다 — 조용한 프레임이 이어지면 창 메시지까지 잔다.
         */
        uint8                  _bEditorQuiet : 1;
        [[maybe_unused]] uint8 _reserved     : 5;

        /** @brief 에디터가 없을 때의 답(둘 다 돈다)으로 시작합니다. */
        ModuleFrameState()
            : _bGameplayActive{ SW_TRUE }
            , _bTickScene{ SW_TRUE }
            , _bEditorQuiet{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /**
     * @class IHostLoop
     * @brief 호스트 모듈과 동적 적재기(`DynamicGameModuleLoader`)가 보는 게임 호스트 루프입니다. 구현은 `GameHostLoop` 하나이고 둘보다 오래 산다(둘을 소유한다).
     * @details 둘은 DevTools(Engine.Dev 칸)에 있어 Host 칸의 `GameHostLoop` 헤더를 볼 수 없다. 그래서 둘이 부르는 지점을 여기 모은다.
     */
    class IHostLoop
    {
    public:
        virtual ~IHostLoop() = default;

        /** @brief 앞 인스턴스 · 씬 · 인스턴스 수명 상태가 모두 사라지고 새 인스턴스가 서기 전에 불립니다(`restartGame`). */
        using GameInstanceEndedDelegate = Delegate<void()>;

        /**
         * @brief 게임 인스턴스를 상태 복원 없이 내리고 활성 씬을 닫은 뒤 새로 만듭니다(프로세스 기동과 같은 빈 자리). 새 인스턴스의 초기화가 기동 때처럼 첫 씬을 요청하고 벤치를 세운다.
         *        게임 스레드에서만 부릅니다.
         * @details 시나리오 체인이 단계마다 게임의 기동 흐름을 처음부터 다시 돌게 합니다. 언리얼 PIE 가 플레이마다 새 GameInstance 를 만드는 것과 같다 — 앞 단계의 게임 상태가 다음 단계로 새지 않는다.
         *          호스트는 이 루프를 호스트 범위에 걸고(`HostLaunch::addGameHostSubsystem`), 루프가 없는 곳(테스트 하네스)은 건너뛴다.
         * @return 게임 인스턴스가 없었거나 새로 만들지 못했으면 false 입니다(그러면 게임이 없다).
         */
        [[nodiscard]] virtual bool restartGame( const GameInstanceEndedDelegate& onInstanceEnded ) = 0;

        /**
         * @brief 모듈 인스턴스를 안전하게 종료합니다(워커 비우기, 상태 보존, 파괴 순서).
         * @param bReleaseAPITable true 면 API 테이블과 타입 등록까지 해제합니다(모듈 언로드 직전). 같은 모듈로 다시 만들 때는 false 입니다.
         */
        virtual void suspendModules( ModuleScope scope, bool bReleaseAPITable, FlushReason reason ) = 0;
        /** @brief 리로드 그래프를 깨진 상태로 표시해 이후 리로드를 막습니다. */
        virtual void markReloadGraphBroken( const utf8* pReason ) = 0;
        /**
         * @brief 호스트 서브시스템 범위를 새로 채워 모듈의 @p registerService 에 넘기고 @p inoutServices 를 그것으로 바꿉니다. @p registerService 가 비었으면 아무것도 하지 않습니다.
         * @details 새 범위를 넘긴 뒤에 앞 범위를 놓는다 — 모듈이 앞 범위를 들고 있는 동안 사라지지 않게. @p bGameModule 이면 게임에 허용된 것만 채운다.
         */
        virtual void relinkModuleSubsystems( void ( *registerService )( const ISubsystemLocator* pService ), unique_ptr<SubsystemCollection>& inoutServices, bool bGameModule ) const = 0;
        /** @brief 이번 프레임 상태를 호스트 모듈이 채웁니다(뷰 RT, 씬 틱 여부). */
        virtual ModuleFrameState& getMutableFrameState() = 0;
        /** @brief 이번 프레임의 뷰 요청을 호스트 모듈이 채웁니다(인스턴스를 없앨 때는 비운다). */
        virtual FrameViewports& getMutableViews() = 0;
        virtual RHI*            getRHI() const    = 0;
        virtual GenericWindow*  getWindow() const = 0;
        /**
         * @brief 렌더 스레드가 받은 패킷을 다 그릴 때까지 기다립니다(GPU 는 기다리지 않는다). 렌더 스레드가 없으면 바로 돌아옵니다.
         * @details 패스 병렬 기록 중에는 리소스 표를 바꿀 수 없다(`IRHIDevice::setParallelRecording`). 호스트 모듈이 그 순서를 스스로 보장하지 못하는
         *          프레임(새로 만든 에디터 인스턴스의 첫 UI 프레임)에서 부릅니다.
         */
        virtual void waitRenderThreadIdle() = 0;
        /**
         * @brief 렌더 워커, GPU, 태스크가 하던 일이 모두 끝날 때까지 기다립니다. 모듈을 언로드하기 전에 반드시 거친다.
         * @details 태스크 대기가 시한을 넘기면 @p reason 이 종료가 아닐 때만 리로드 그래프를 막는다.
         */
        virtual void flushRenderWorkers( FlushReason reason ) = 0;

        // ---- 동적 적재기가 부르는 리로드 지점 ----
        /**
         * @brief 게임 모듈이 다시 로드된 직후(또는 기동 · 장치 교체가 테이블을 다시 받을 때) 불립니다. API 를 바인딩하고 인스턴스를 만든 뒤 상태를 복원합니다.
         * @param library 새로 로드된 라이브러리. 비었으면 적재기가 든 핸들을 쓴다(정적 링크는 늘 빈 핸들).
         * @return 게임 인스턴스가 섰으면 true 입니다.
         */
        [[nodiscard]] virtual bool onAfterGameReload( DynamicLibraryView library ) = 0;
        /**
         * @brief 새 게임 모듈이 리로드 직후 결함을 냈을 때 불립니다. 인스턴스와 API 테이블을 모듈을 부르지 않고 버립니다.
         * @param faultCode 예외 코드(Windows) 또는 시그널 번호(리눅스)
         */
        virtual void onGameReloadFault( uint32 faultCode ) = 0;
        /**
         * @brief 리로드 배치 직전에 게임을 내립니다(게임 상태를 먼저 저장한다).
         * @return 게임 상태를 저장하지 못해 아무것도 언로드하지 않았으면 false 입니다. 그러면 리로드를 취소하고 옛 게임 모듈이 계속 돈다.
         */
        [[nodiscard]] virtual bool suspendGameForReload() = 0;
    };

    /**
     * @class IHostModule
     * @brief 루프가 프레임 · 기동 · 내리기 · 장치 교체의 정해진 자리에서 부르는 호스트 모듈입니다. 루프가 소유하고(`GameHostLoop::setHostModule`) 게임 스레드에서만 부른다.
     */
    class IHostModule
    {
    public:
        virtual ~IHostModule() = default;

        /** @brief 매니페스트에서 호스트 모듈이 쓸 것(켜졌는지 · 확장 모듈 목록)을 읽어 둡니다. 게임 모듈 라이브러리를 올리기 전에 불린다(카탈로그는 `start` 에 없다). */
        virtual void readModuleCatalog( const ModuleCatalog& catalog, const ModuleResolution& resolution ) = 0;
        /**
         * @brief 게임 다음에 호스트 모듈 인스턴스를 세웁니다(`GameHostLoop::initialize` 의 끝).
         * @return false 면 기동 실패다.
         */
        [[nodiscard]] virtual bool start() = 0;

        /** @brief 이번 프레임에 게임 로직을 돌려야 하는지입니다(에디터는 Play 중일 때만). `GameHostLoop::beginFrame` 이 한 번 고정한다. */
        virtual bool isGameplayActive() const = 0;
        /** @brief 월드 플레이 상태를 호스트 모듈이 정하면 true 입니다(에디터의 Play, Stop). false 면 루프가 월드를 플레이 상태로 켠다. */
        virtual bool canControlWorldPlay() const = 0;
        /** @brief UI 프레임을 돌리고 그 결과(뷰 RT, 씬 틱 여부, 다시 그릴 까닭)를 루프의 프레임 상태에 확정합니다. 게임 업데이트 뒤 · 페이싱 앞이다. */
        virtual void updateUI() = 0;
        /** @brief 월드 틱 뒤에 프레임을 닫습니다(에디터의 Step 소비). */
        virtual void endFrame() = 0;
        /** @brief 네이티브 창 이벤트를 먼저 받습니다. @return 가로챘으면 true 입니다(게임 입력에 넘기지 않는다). */
        [[nodiscard]] virtual bool processEvent( const NativeWindowEvent& event ) = 0;
        /** @brief 이번 프레임에 씬 뷰를 그리는 카메라입니다. 없으면 nullptr 입니다. */
        virtual CameraComponent* getSceneViewCamera() const = 0;

        /**
         * @brief 무엇을 언로드하든 그 전에, 게임 상태를 저장하기 전에 불립니다.
         * @return 플레이 세션을 이 내리기 너머로 잇는다면 true 입니다(에디터 PIE 의 리로드 · 백엔드 교체). false 면 루프가 호스트 모듈을 내린 뒤 월드를 멈춘다.
         */
        [[nodiscard]] virtual bool onBeforeSuspendModules( FlushReason reason ) = 0;
        /** @brief 렌더 워커와 태스크를 비우기 앞에서 불립니다. 종료(`FlushReason::Shutdown`)면 백그라운드 일에 중단 신호를 올린다. */
        virtual void onBeforeFlushWorkers( FlushReason reason ) = 0;
        /** @brief `ModuleScope::Host` · `Both` 를 내릴 때 게임보다 먼저 불립니다. @p bReleaseAPITable 은 `IHostLoop::suspendModules` 와 같다. */
        virtual void suspend( bool bReleaseAPITable ) = 0;
        /**
         * @brief 장치를 다시 만든 뒤 게임 다음에 불립니다(`suspend( false )` 의 짝). 같은 API 표로 인스턴스를 다시 세운다.
         * @return false 면 장치 교체가 종료를 요청한다.
         */
        [[nodiscard]] virtual bool recreate() = 0;
    };
} // namespace sw
