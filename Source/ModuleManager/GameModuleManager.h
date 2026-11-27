/**
 * @file ModuleManager/GameModuleManager.h
 * @brief 게임 모듈의 수명 주기를 관리합니다. 라이브러리 로드, 게임 API 바인딩, 게임 업데이트, 게임 쪽 핫 리로드를 맡으며 App 과 Server 가 함께 씁니다.
 *
 * @note 호스트와 모듈 사이 계약(ModuleAPI)의 수명 주기를 실행 파일 쪽에서 맡습니다. 에디터 인스턴스, 에디터 리로드, 에디터 UI, RHI 교체 뒤의
 *       재초기화의 호스트 몫은 개발 전용 `EditorGameModuleManager`(DevTools/Host, 배포는 짓지 않는다)가 이 클래스 위에 구현합니다(장치 교체의 순서는 이 클래스의 `applyPendingDeviceChange`). 의존은 그쪽에서 여기로 한 방향입니다.
 * @note 모듈을 잇는 방식(개발은 동적 라이브러리 · 리로드 매니저, 정적 모듈 구성은 정적 링크)은 리로드 매니저 창구(`IModuleHotReloadManager` — 정적 구성은 nullptr)와
 *       `build::kStaticModules` 로 가른다. 한쪽 구성에만 있는 함수를 부르는 `exportGameAPITable` 만 `SW_WITH_DYNAMIC_MODULES` 로 가른다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Graphics/View/FrameViewports.h"
#include "Engine/Module/IModuleLoaderSubsystem.h"

#include "ModuleAPI/ABI/GameAPI.h"
#include "ModuleAPI/Service/IModuleCompiler.h"

#include "ModuleManager/IReloadableModuleClient.h"
#include "ModuleManager/ModuleManagerAPI.h"

namespace sw
{
    struct ModuleAPISymbols;
    struct ModuleResolution;
    struct NativeWindowEvent;

    class CameraComponent;

    class IEngineRenderDriver;
    class GenericWindow;
    class QuitRequestSubsystem;
    class IModuleHotReloadManager;
    class ModuleCatalog;
    class RHI;
    class SceneSubsystem;
    class IEngineUIDriver;

    /** @brief 모듈 인스턴스를 종료할 범위입니다. `Host` 는 호스트 모듈(App 의 에디터)이고, 그것이 없는 호스트(전용 서버)에서는 종료할 것이 없습니다. */
    enum class ModuleScope : uint8
    {
        Host,
        Game,
        Both
    };

    /** @brief 모듈을 내리기 전에 워커를 비우는 까닭입니다. 비우기가 시한을 넘겼을 때 리로드 그래프를 막을지가 이것으로 갈립니다. */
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
     *          beginFrame(게임 업데이트 전)에서, 씬 틱 여부는 updateHostModuleUI(에디터가 이번 프레임 입력을 처리한 뒤)에서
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
} // namespace sw

namespace sw
{
    /**
     * @class GameModuleManager
     * @brief 게임 모듈의 수명 주기와 게임 API 바인딩을 감쌉니다(App 과 Server 공통).
     *
     * @details
     *   실행 파일이 unique_ptr 로 소유합니다. 전용 서버는 이 클래스를 그대로(`initializeDedicatedServer`), App 은 이 클래스를, 에디터를 켠 개발 실행(`-EnableEditor`)은 개발 계층이 만든 파생 클래스 `EditorGameModuleManager` 를 씁니다.
     *   - 핫 리로드 때 onBefore/onAfter 콜백이 자동으로 불립니다.
     *   - 모듈을 언로드하는 경로는 `suspendModules` 하나입니다. 호스트 모듈(에디터)이 끼어드는 지점은 아래 보호 가상 함수들입니다.
     *
     *   파생 클래스는 소멸자에서 `shutdown()` 을 먼저 부릅니다. 이 클래스의 소멸자 안에서는 가상 함수가 파생 클래스 쪽으로 가지 않기 때문입니다.
     */
    class SW_MODULEMANAGER_API GameModuleManager : public IGameRestarter
    {
    public:
        // 1) 생성 · 소멸과 initialize/shutdown
        GameModuleManager();
        ~GameModuleManager() override;

        GameModuleManager( const GameModuleManager& )            = delete;
        GameModuleManager& operator=( const GameModuleManager& ) = delete;

        /**
         * @brief 이미 로드된 모듈의 라이브러리 핸들을 반환합니다. 핫 리로드가 없으면(Shipping) 항상 빈 핸들입니다.
         * @details 모듈 수명은 이 클래스가 압니다. 부르는 쪽이 ModuleHotReloadManager 를 직접 알 필요가 없습니다. RHI 백엔드 교체가
         *          모듈을 다시 만들 때 이 핸들로 같은 DLL 을 다시 바인딩합니다.
         */
        DynamicLibraryView getLoadedModuleHandle( string_view moduleName ) const;

        /**
         * @brief 타입 공급자 모듈(GameFramework, 키트, SWGame)의 라이브러리를 로드해 그 타입을 등록합니다. 인스턴스는 만들지 않습니다.
         * @details 기동 단계 `ModuleLoadStage` 의 호스트 로더(`App`, `Server`)가 부릅니다. 이것이 끝나야 엔진이 씬을 읽습니다. 게임 인스턴스는
         *          그 뒤 기동 함수(`initializeDedicatedServer`, `initializeClient`)가 만듭니다. Shipping 은 모듈이 정적 링크라 로드할 것이 없습니다.
         *          무엇을 어떤 순서로 로드할지는 모듈 매니페스트의 해석 결과(@p resolution)가 정합니다. 켜진 GameFramework, 키트, SWGame 을 로드 순서대로
         *          (의존이 먼저) 로드합니다. 키트의 리로드 의존은 매니페스트의 `_listDependency` 입니다.
         * @param pModuleHotReloadManager Dev 모드 전용 모듈 매니저(Shipping 에서는 nullptr)
         * @param catalog 매니페스트 번들(`Bin/Modules/<모듈>.module.json`)
         * @param resolution `catalog.resolve` 결과
         */
        [[nodiscard]] virtual bool loadModuleLibraries( IModuleHotReloadManager* pModuleHotReloadManager, const ModuleCatalog& catalog, const ModuleResolution& resolution );
        /**
         * @brief 전용 서버로 게임 인스턴스를 만듭니다. 창, RHI, 렌더 스레드, 에디터가 없고 게임은 `initialize( nullptr )`(창 없음)를 받습니다.
         * @details 모듈 콜백, 핫 리로드(Dev), 상태 보존은 App 과 같습니다.
         */
        [[nodiscard]] bool initializeDedicatedServer( IModuleHotReloadManager* pModuleHotReloadManager );
        /**
         * @brief 모듈 인스턴스를 종료하고, 레지스트리에 걸어 둔 이 객체의 콜백(구독)을 놓습니다.
         * @details 콜백은 이 객체의 메서드를 가리킵니다. 실행 파일이 이 객체를 레지스트리보다 먼저 지우므로, 놓지 않으면 그 사이에
         *          리로드가 돌 때 이미 사라진 객체를 부르게 됩니다. 놓는 것은 이 객체가 건 것뿐입니다(서버가 건 배치 콜백은 그대로다).
         */
        void shutdown();

        /**
         * @brief 게임 인스턴스를 상태 복원 없이 내리고 활성 씬을 닫은 뒤 새로 만듭니다(`IGameRestarter` — 시나리오 체인의 단계 사이).
         * @details 활성 씬이 남아 있으면 새 인스턴스가 다시 선 인스턴스로 여겨 첫 씬을 요청하지 않는다(`GameSceneSubsystem::requestFirstScene`) — 그래서 씬을 닫는다.
         *          에디터 인스턴스는 건드리지 않는다.
         */
        [[nodiscard]] bool restartGame( const GameInstanceEndedDelegate& onInstanceEnded ) override;

        // 2) 프레임 단위 처리
        /**
         * @brief 이번 프레임의 게임플레이 활성 여부를 확정합니다. 게임 업데이트보다 먼저 부릅니다.
         * @details 고정 스텝이 여러 번 돌아도 호스트 모듈(에디터)에 다시 묻지 않도록 여기서 한 번 고정한다.
         */
        void beginFrame();
        /** @brief 게임 업데이트를 호출합니다. */
        /**
         * @brief 한 프레임의 게임 걸음입니다 — 고정 스텝 @p fixedStepCount 번(`fixedUpdateGame`) 뒤 가변 갱신(`updateGame`). 호스트(App · Server)가 이것 하나로 부른다.
         * @details 두 실행 파일이 같은 순서와 프로파일 구간(`GT.Game.fixedUpdate` · `GT.Game.update`)을 각자 적었다(언리얼 `FEngineLoop::Tick` 의 게임 틱 자리).
         */
        void updateGameFrame( float32 fixedDeltaTime, uint32 fixedStepCount, float32 deltaTime );
        void updateGame( float32 deltaTime );
        /** @brief 물리 같은 고정 주기 게임 업데이트를 호출합니다. */
        void fixedUpdateGame( float32 fixedDeltaTime );

        /** @brief 이번 프레임의 모듈 상태를 반환합니다. beginFrame 뒤에만 유효합니다. */
        const ModuleFrameState& getFrameState() const { return _frameState; }
        /** @brief 호스트 모듈(에디터)이 이번 프레임에 그려 달라고 요청한 게임 뷰와 씬 뷰 RT 입니다(`updateHostModuleUI` 가 샘플한다). 둘 다 비면 백버퍼에 바로 그립니다. */
        const FrameViewports& getViews() const { return _views; }
        /**
         * @brief 클라이언트 호스트(App)의 기동입니다 — 콜백을 등록하고 게임 인스턴스를 만듭니다(게임 모듈 라이브러리는 `loadModuleLibraries` 가 이미 로드했습니다).
         * @details 에디터 구성(`DevTools/Host/Client/EditorGameModuleManager` — 개발 계층이 만든다)은 게임 다음에 에디터를 세운다. 전용 서버는 `initializeDedicatedServer` 다.
         */
        [[nodiscard]] virtual bool initializeClient( IModuleHotReloadManager* pModuleHotReloadManager, RHI* pRHI, GenericWindow* pWindow, IEngineRenderDriver* pRenderDriver )
        {
            return initializeGame( pModuleHotReloadManager, pRHI, pWindow, pRenderDriver );
        }
        // 호스트 모듈(에디터)의 프레임 지점 — App 이 프레임마다 부른다. 이 클래스(배포 App · 전용 서버)는 아무것도 하지 않는다.
        /** @brief 호스트 모듈의 UI 프레임을 돌리고 그 결과(뷰 RT, 씬 틱 여부, 다시 그릴 까닭)를 프레임 상태에 확정합니다. 게임 업데이트 뒤 · 페이싱 앞에 부릅니다. */
        virtual void updateHostModuleUI() {}
        /** @brief 월드 틱 뒤에 호스트 모듈의 프레임을 닫습니다(에디터의 Step 소비). */
        virtual void endHostModuleFrame() {}
        /** @brief 네이티브 창 이벤트를 호스트 모듈에 먼저 보냅니다. @return 호스트 모듈이 가로챘으면 true 입니다(게임 입력에 넘기지 않는다). */
        [[nodiscard]] virtual bool processHostModuleEvent( const NativeWindowEvent& event )
        {
            (void)event;
            return false;
        }
        /** @brief 이번 프레임에 씬 뷰를 그리는 호스트 모듈의 카메라입니다. 호스트 모듈이 없으면 nullptr 입니다. */
        virtual CameraComponent* getSceneViewCamera() const { return nullptr; }
        /** @brief 모듈 컴파일러입니다(개발 잇기만 만든다 — 배포는 nullptr). 에디터 모듈의 서비스 범위에 `IModuleCompiler` 로 건다(`fillModuleSubsystemScope`). */
        IModuleCompiler* getModuleCompiler() const { return _moduleCompiler.get(); }

        // 3) HotReload 콜백. 리로드 매니저에 건 주인 창구(`GameReloadClient` · `KitReloadClient`)가 부른다
        /** @brief 게임 모듈을 언로드하기 직전에 불립니다. 상태를 보존하고 인스턴스를 해제합니다. */
        void onBeforeGameReload();
        /**
         * @brief 게임 모듈이 다시 로드된 직후에 불립니다. API 를 바인딩하고 인스턴스를 만든 뒤 상태를 복원합니다.
         * @param library 새로 로드된 라이브러리. 배포 구성은 정적 링크라 쓰지 않습니다.
         */
        void onAfterGameReload( DynamicLibraryView library );
        /** @brief GameFramework 와 키트 DLL 을 언로드하기 직전에 불립니다. 게임과 같은 절차를 밟습니다. */
        void onBeforeGameplayDLLReload();
        /**
         * @brief 키트 DLL 이 다시 로드된 직후에 불립니다. 씬이 캐시한 TypeInfo 포인터를 새 DLL 의 것으로 바꿉니다.
         * @details 이 작업을 빠뜨리면 살아 있는 오브젝트가 언로드된 DLL 의 TypeInfo 를 가리킵니다.
         */
        void onAfterGameplayDLLReload( DynamicLibraryView library );
        /**
         * @brief 연쇄 교체 대상이 모두 준비된 뒤 첫 commit 직전에 불립니다. 게임 쪽 모듈(SWGame · GameFramework · 키트)이 섞여 있으면 게임을 먼저 언로드합니다.
         * @details 에디터 모듈과 에디터 확장(`GF_EditorPlugin_*`)만의 배치는 게임을 건드리지 않는다 — 언로드하면 다시 만들 쪽(게임 리로드 콜백)이 오지 않아
         *          게임 인스턴스가 사라지고 씬 저장이 막힌 채 남는다.
         * @param listModuleName 이번 배치에서 교체될 모듈 이름들
         * @return 게임 상태를 저장하지 못해 아무것도 언로드하지 않았으면 false 를 반환합니다. 그러면 리로드를 취소하고 옛 게임 모듈이 계속 돕니다.
         */
        [[nodiscard]] bool onBeforeCommitBatch( const vector<string>& listModuleName );
        /**
         * @brief 새 게임 라이브러리가 이 호스트와 같은 API 테이블로 빌드됐는지 확인합니다(ABI 버전, 지문, `exportGameAPI`). 옛 라이브러리를 언로드하기 전에 불립니다.
         * @details 여기서 거절하면 옛 게임이 그대로 돈다. 같은 검사를 옛 라이브러리를 언로드한 뒤(`onAfterGameReload`)에야 하면 거절이 곧 게임을 잃는 일이 된다.
         */
        bool isGameLibraryUsable( DynamicLibraryView library ) const;
        /**
         * @brief 새 게임 모듈이 리로드 직후 결함을 냈을 때 불립니다. 인스턴스와 API 테이블을 모듈을 부르지 않고 버립니다.
         * @param faultCode 예외 코드(Windows) 또는 시그널 번호(리눅스)
         */
        void onGameReloadFault( uint32 faultCode );

        /**
         * @brief 모듈 인스턴스를 안전하게 종료합니다(워커 비우기, 상태 보존, 파괴 순서).
         * @param scope 종료할 대상
         * @param bReleaseAPITable true 면 API 테이블과 타입 등록까지 해제합니다(모듈 언로드 직전). RHI 핫스왑처럼 **같은 모듈로 다시
         *        만들** 때는 false 이고, 테이블을 그대로 재사용합니다.
         * @param reason 워커를 비우는 까닭(`flushRenderWorkers`)
         * @details 종료, 핫 리로드, RHI 핫스왑이 모두 이 순서를 지켜야 합니다. 사유마다 따로 조립하면 한 곳만 고치고 나머지를
         *          빠뜨리게 됩니다.
         */
        void suspendModules( ModuleScope scope, bool bReleaseAPITable, FlushReason reason );
        /**
         * @brief 렌더 워커, GPU, 태스크가 하던 일이 모두 끝날 때까지 기다립니다. 모듈을 언로드하기 전에 반드시 거치는 함수입니다.
         * @details 디바이스가 없는 RHI 도 여기에 들어옵니다(백엔드 교체 실패). 그래서 `hasDevice()` 를 먼저 확인합니다.
         *          태스크 대기가 시한을 넘기면 @p reason 이 종료가 아닐 때만 리로드 그래프를 막습니다.
         */
        void flushRenderWorkers( FlushReason reason );
        /** @brief 리로드 그래프를 깨진 상태로 표시해 이후 리로드를 막습니다. 배포 구성에서는 아무 일도 하지 않습니다. */
        void markReloadGraphBroken( const utf8* pReason );

        // 4) 모듈 바인딩
        /** @brief 게임 API 테이블을 바인딩합니다. 배포 구성은 정적 `exportGameAPI` 를, 개발 구성은 DLL 심볼을 씁니다. */
        [[nodiscard]] bool bindGameAPI( DynamicLibraryView library );

        // 5) 장치 교체 · 다시 만들기
        /**
         * @brief 예약된 장치 교체 · 다시 만들기를 적용합니다 — 게임 · 호스트 모듈 인스턴스를 내리고(API 표는 둔다) → 렌더러가 장치를 다시 만들고 → 기동과 같은 순서(게임, 호스트 모듈)로 다시 세운다.
         * @details 순서는 `DeviceChangeSequence` 하나가 안다. 개발 구성의 백엔드 교체와 배포도 쓰는 장치 분실 재생성(`RHIDeviceLostPolicy::Recreate`)이 같은 길이다.
         *          호스트(App)가 프레임 경계에서 부른다. 쓸 장치가 없거나 모듈을 다시 세우지 못하면 @p quitRequest 에 종료를 건다. 렌더러가 없는 호스트(전용 서버)는 할 일이 없다.
         * @return 예약이 없거나 요청대로 섰으면 true 입니다(`DeviceChangeSequence::apply`).
         */
        [[nodiscard]] bool applyPendingDeviceChange( QuitRequestSubsystem& quitRequest );

    protected:
        /**
         * @brief 콜백을 등록하고 게임 인스턴스를 만듭니다(게임 모듈 라이브러리는 `loadModuleLibraries` 가 이미 로드했습니다). App 과 서버 기동의 공통 본체입니다.
         * @param pRHI 활성 RHI. 주면 게임은 디바이스가 있어야 만들어지고, nullptr 이면(전용 서버) 디바이스 없이 만듭니다.
         * @param pWindow 플랫폼 창(없으면 nullptr)
         * @param pRenderDriver 렌더러 창구(워커 비우기용, 없으면 nullptr)
         */
        [[nodiscard]] bool initializeGame( IModuleHotReloadManager* pModuleHotReloadManager, RHI* pRHI, GenericWindow* pWindow, IEngineRenderDriver* pRenderDriver );
        /**
         * @brief 호스트 서브시스템 범위를 새로 채워 모듈의 @p bindService 에 넘기고 @p inoutServices 를 그것으로 바꿉니다. @p bindService 가 비었으면(API 표가 없다) 아무것도 하지 않습니다.
         * @details 새 범위를 넘긴 뒤에 앞 범위를 놓는다 — 모듈이 앞 범위를 들고 있는 동안 사라지지 않게. 게임 · 에디터 모듈이 같은 길을 쓴다(@p bGameModule 은 `fillModuleSubsystemScope` 와 같다).
         */
        void rebindModuleSubsystems( void ( *bindService )( const ISubsystemLocator* pService ), unique_ptr<SubsystemCollection>& inoutServices, bool bGameModule ) const;

        /** @brief 이번 프레임 상태를 호스트 모듈이 채웁니다(뷰 RT, 씬 틱 여부). */
        ModuleFrameState& getMutableFrameState() { return _frameState; }
        /** @brief 이번 프레임의 뷰 요청을 호스트 모듈이 채웁니다(인스턴스를 없앨 때는 비운다). */
        FrameViewports&          getMutableViews() { return _views; }
        IModuleHotReloadManager* getModuleHotReloadManager() const { return _pModuleHotReloadManager; }
        /** @brief 리로드 매니저에 건 콜백의 구독을 이 객체의 수명에 묶습니다(`shutdown` 이 놓는다). */
        void holdReloadSubscription( Subscription subscription ) { _listReloadSubscription.push_back( std::move( subscription ) ); }
        RHI* getRHI() const { return _pRHI; }
        /**
         * @brief 렌더 스레드가 받은 패킷을 다 그릴 때까지 기다립니다(GPU 는 기다리지 않는다). 렌더 스레드가 없으면 바로 돌아옵니다.
         * @details 패스 병렬 기록 중에는 리소스 표를 바꿀 수 없다(`IRHIDevice::setParallelRecording`). 호스트 모듈이 그 순서를 스스로 보장하지 못하는
         *          프레임(새로 만든 에디터 인스턴스의 첫 UI 프레임)에서 부릅니다.
         */
        void           waitRenderThreadIdle();
        GenericWindow* getWindow() const { return _pWindow; }

        // 호스트 모듈(App 의 에디터)이 끼어드는 지점. 이 클래스만으로는(전용 서버) 모두 아무 일도 하지 않는다.
        /** @brief 이번 프레임에 게임 로직을 돌려야 하는지 반환합니다. 호스트 모듈이 없으면 항상 true 입니다. */
        virtual bool queryGameplayActive() const { return true; }
        /** @brief 월드 플레이 상태를 호스트 모듈이 정하면 true 를 반환합니다(에디터의 Play, Stop). false 면 `beginFrame` 이 월드를 플레이 상태로 켭니다. */
        virtual bool canControlWorldPlay() const { return false; }
        /**
         * @brief 무엇을 언로드하든 그 전에 불립니다. 게임 상태를 저장하기 전입니다.
         * @return 호스트 모듈이 플레이 세션을 이 내리기 너머로 잇는다면 true 입니다 — 월드를 플레이 중으로 둔다(에디터 PIE 의 리로드 · 백엔드 교체).
         *         false 면 호스트 모듈을 내린 뒤 월드를 멈춘다(종료 · 호스트 모듈 없음).
         */
        [[nodiscard]] virtual bool onBeforeSuspendModules( FlushReason reason )
        {
            (void)reason;
            return false;
        }
        /** @brief `ModuleScope::Host` 와 `Both` 를 종료할 때 게임보다 먼저 불립니다(에디터 인스턴스 파괴). */
        virtual void suspendHostModule( bool bReleaseAPITable ) { (void)bReleaseAPITable; }
        /**
         * @brief 장치를 다시 만든 뒤 게임 다음에 불립니다(`applyPendingDeviceChange` — `suspendHostModule( false )` 의 짝). 호스트 모듈 인스턴스를 같은 API 표로 다시 세운다.
         * @return 호스트 모듈이 없거나 다시 섰으면 true 입니다. false 면 장치 교체가 종료를 요청한다.
         */
        [[nodiscard]] virtual bool recreateHostModule() { return true; }
        /** @brief 렌더 워커와 태스크를 비우기 앞에서 불립니다. 호스트 모듈(에디터)의 백그라운드 일에 종료 신호를 올린다(`FlushReason::Shutdown` 일 때만 뜻이 있다). */
        virtual void onBeforeFlushWorkers( FlushReason reason ) { (void)reason; }
        /** @brief 렌더 워커와 GPU 를 비운 직후, 태스크를 기다리기 전에 불립니다(에디터의 렌더 대기 표시를 버립니다). */
        virtual void onRenderWorkersFlushed() {}

    private:
        /** @brief 게임 모듈 라이브러리의 ABI · API 표 심볼 이름입니다(리로드 전 검사 `isGameLibraryUsable` 와 개발 구성의 바인딩이 같이 쓴다). */
        static const ModuleAPISymbols& getModuleSymbols();
        /**
         * @brief `initializeGame` 의 끝 — 게임 인스턴스를 세웁니다. 개발은 모듈 컴파일러와 리로드 매니저의 비우기 · "리로드 직후" 콜백을 걸고 그 콜백을 한 번 돌리며,
         *        정적 모듈 구성은 정적 링크 테이블로 바로 세운다(`build::kStaticModules`).
         * @return 개발 구성에서 리로드 매니저가 게임 인스턴스를 세우지 못하면 false 입니다.
         */
        [[nodiscard]] bool startGameInstance();
        /** @brief `_gameAPI` 를 채웁니다. 개발은 @p library 의 심볼(ABI 대조 포함), 정적 모듈 구성은 링크된 `exportGameAPI` 다(이 함수만 `SW_WITH_DYNAMIC_MODULES` 로 가른다). */
        [[nodiscard]] bool exportGameAPITable( DynamicLibraryView library );
        /** @brief 호스트가 모듈에 넘기는 서비스 테이블을 채웁니다. @p bGameModule 이면 게임에 허용된 것(GameVisible)만 채웁니다. */
        void fillModuleSubsystemScope( SubsystemCollection& outScope, bool bGameModule ) const;
        /** @brief 장치를 다시 만든 뒤 게임을 다시 만듭니다. 테이블이 비었으면 모듈에서 다시 바인딩합니다. */
        [[nodiscard]] bool recreateGameInstance();
        /** @brief 호스트 서브시스템 범위를 다시 만들어 게임 모듈에 넘깁니다(게임에 허용된 것만 겁니다). */
        void rebindGameSubsystems() { rebindModuleSubsystems( _gameAPI.bindService, _gameServices, true ); }
        /** @brief 게임 인스턴스를 shutdown, destroy 하고 핸들을 비웁니다. @p bReleaseAPITable 은 `suspendModules` 와 같습니다. */
        void destroyGameInstance( bool bReleaseAPITable );
        /**
         * @brief 이미 바인딩한 API 테이블로 게임 인스턴스를 만들고 초기화합니다. 실패하면 정리한 뒤 false 를 반환합니다.
         * @note RHI 를 받은 호스트는 디바이스가 없으면 만들지 않습니다. `RHI::getDevice()` 는 널 참조를 반환하므로, 디바이스가 없는 상태에서
         *       호출하면 그 자리에서 죽습니다.
         */
        [[nodiscard]] bool createGameInstance();

        /**
         * @brief 게임이 자기 상태를 직렬화해 두게 합니다(리로드 사이에 보존할 상태).
         * @return 게임이 직렬화를 실패로 알렸으면 false 를 반환합니다. 게임이 없거나 저장할 상태가 없으면 true 입니다.
         */
        [[nodiscard]] bool captureGameState();
        /**
         * @brief `suspendModules` 의 본체입니다.
         * @param bKeepGameOnCaptureFailure true 면 게임 상태를 저장하지 못했을 때 아무것도 언로드하지 않고 false 를 반환합니다(리로드 직전).
         *        종료나 RHI 교체처럼 상태를 넘겨받을 새 라이브러리가 없으면 false 로 둡니다.
         */
        [[nodiscard]] bool suspendModulesInternal( ModuleScope scope, bool bReleaseAPITable, bool bKeepGameOnCaptureFailure, FlushReason reason );
        /** @brief 보존해 둔 상태를 새 인스턴스에 복원합니다. 실패하면 버리지 않고 다음 리로드까지 보관합니다. */
        void restoreGameState();

    private:
        /** @brief SWGame 의 주인 창구입니다. 리로드 단계를 이 호스트의 게임 콜백으로 잇는다(다중 상속 대신 멤버 객체). */
        class GameReloadClient final : public IReloadableModuleClient
        {
        public:
            explicit GameReloadClient( GameModuleManager& owner )
                : _owner( owner ) {}
            void               onBeforeReload() override { _owner.onBeforeGameReload(); }
            void               onAfterReload( DynamicLibraryView library ) override { _owner.onAfterGameReload( library ); }
            void               onReloadFault( uint32 faultCode ) override { _owner.onGameReloadFault( faultCode ); }
            [[nodiscard]] bool isLibraryUsable( DynamicLibraryView library ) override { return _owner.isGameLibraryUsable( library ); }

        private:
            GameModuleManager& _owner;
        };
        /**
         * @brief GameFramework 키트 모듈의 주인 창구입니다(키트 모두가 하나를 같이 건다).
         * @details 키트는 API 테이블이 없어 새 라이브러리 검사는 리로드 매니저의 엔진 ABI 다이제스트 · 정적 등록자 대조로 끝난다.
         *          결함은 리로드 직후의 호스트 콜백에서만 날 수 있고 버릴 인스턴스가 없어 기록만 한다(그래프는 매니저가 막는다).
         */
        class KitReloadClient final : public IReloadableModuleClient
        {
        public:
            explicit KitReloadClient( GameModuleManager& owner )
                : _owner( owner ) {}
            void               onBeforeReload() override { _owner.onBeforeGameplayDLLReload(); }
            void               onAfterReload( DynamicLibraryView library ) override { _owner.onAfterGameplayDLLReload( library ); }
            void               onReloadFault( uint32 faultCode ) override;
            [[nodiscard]] bool isLibraryUsable( DynamicLibraryView library ) override;

        private:
            GameModuleManager& _owner;
        };

        GameReloadClient _gameReloadClient{ *this };
        KitReloadClient  _kitReloadClient{ *this };

        unique_ptr<IModuleCompiler> _moduleCompiler; ///< 개발 잇기(`SW_WITH_DYNAMIC_MODULES` 구역)가 리로드 매니저에게서 받는다(`IModuleHotReloadManager::createModuleCompiler`, 구현은 DevTools) — 배포는 nullptr

        GameAPI    _gameAPI;
        GameHandle _game;
        /** @brief 게임 모듈에 넘긴 호스트 서브시스템 범위입니다(`rebindModuleSubsystems` 가 새로 만든다 — 모듈이 들고 있는 동안 산다). */
        unique_ptr<SubsystemCollection> _gameServices;

        IModuleHotReloadManager* _pModuleHotReloadManager; // 소유하지 않는다.
        RHI*                     _pRHI;                    // 소유하지 않는다.
        GenericWindow*           _pWindow;                 // 소유하지 않는다.
        IEngineRenderDriver*     _pRenderDriver;           // 소유하지 않는다.
        /**
         * @brief 프레임 경로(`beginFrame`)가 쓰는 엔진 서비스입니다. `initializeGame` 이 바인딩된 서비스 테이블에서 한 번 읽습니다(소유하지 않음).
         * @details 비어 있으면 그 일을 건너뜁니다. 종료 · 리로드 경로는 서비스가 이미 해제됐을 수 있어 `engine::areEngineSubsystemsBound()` 로 확인한 뒤 전역 조회를 씁니다.
         */
        SceneSubsystem*  _pSceneManager;
        IEngineUIDriver* _pUIDriver;

        // 핫 리로드 때 게임 상태를 보존하는 재사용 버퍼.
        vector<uint8> _listGameSavedState;
        /** @brief 게임 인스턴스와 함께 내려야 하는 모듈 이름(GameFramework · 키트, SWGame 은 이름으로 따로 본다)입니다. `loadModuleLibraries` 가 채웁니다. */
        vector<string> _listGameScopeModule;

        /** @brief 이번 프레임에 고정한 모듈 상태입니다. */
        ModuleFrameState _frameState;
        /** @brief 이번 프레임에 호스트 모듈이 요청한 뷰입니다(호스트 모듈이 없으면 늘 비어 있다). */
        FrameViewports _views;
        /**
         * @brief 리로드 매니저에 건 이 객체의 콜백(모듈마다의 칸 · 배치 직전 · 워커 비우기)입니다. `shutdown` 이 놓고, 놓지 않았어도 이 객체와 함께 풀립니다.
         * @details 파생 클래스(에디터 모듈 호스트)도 자기 모듈의 칸을 여기에 담습니다(`holdReloadSubscription`).
         */
        vector<Subscription> _listReloadSubscription;
    };
} // namespace sw
