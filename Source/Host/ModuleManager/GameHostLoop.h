/**
 * @file GameHostLoop.h
 * @brief 게임 호스트 루프입니다 — 게임 인스턴스의 기동 · 프레임 · 내리기 · 장치 교체 순서를 한 형식이 들고 App 과 Server 가 함께 씁니다(언리얼 `FEngineLoop` 자리).
 *
 * @note 갈라지는 몫은 상속이 아니라 멤버다. 모듈 적재 방식은 `IGameModuleLoader`(정적 링크 `StaticGameModuleLoader`, 동적 구성 `DynamicGameModuleLoader` —
 *       Dev/Tools/ModuleReload), 에디터를 켠 실행의 호스트 모듈은 `IHostModule`(`EditorHostModule` — Dev/Tools/Host/Client)이다. 둘은 이 형식을 모르고 Engine 의
 *       창구(`IHostLoop` · `IGameModuleLoader`)로만 잇는다. 루프는 부팅 열(`HostLaunch::makeHostLoop`)이 만들고, 동적 적재기 · 호스트 모듈은 개발 계층(`IHostDevLayer`)이 만들어 준다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/Module/GameAPI.h"
#include "Engine/Base/Module/IGameModuleLoader.h"
#include "Engine/Graphics/View/FrameViewports.h"
#include "Engine/Module/IGameRestarter.h"
#include "Engine/Module/IHostModule.h"

namespace sw
{
    class DynamicLibraryView;
    struct ModuleResolution;
    struct NativeWindowEvent;

    class CameraComponent;
    class IEngineRenderer;
    class IHostDevLayer;
    class GenericWindow;
    class IModuleCompiler;
    class QuitRequestSubsystem;
    class ModuleCatalog;
    class RHI;
    class SceneSubsystem;
    class IEngineUI;
} // namespace sw

namespace sw
{
    /**
     * @class GameHostLoop
     * @brief 게임 호스트 루프입니다(App 과 Server 공통). 파일 머리말 참고.
     *
     * @details
     *   부팅 열(`HostLaunch`)이 unique_ptr 로 소유합니다. 기동 진입은 `initialize` 하나입니다(전용 서버는 RHI · 창 · 렌더러가 nullptr).
     *   모듈을 언로드하는 경로는 `suspendModules` 하나입니다. 소멸자가 `shutdown` 을 부른 뒤 호스트 모듈 → 적재기 차례로 사라진다(멤버 선언의 거꾸로).
     */
    class SW_MODULEMANAGER_API GameHostLoop final : public IHostLoop
    {
    public:
        // 1) 생성 · 소멸과 initialize/shutdown
        /** @brief 적재기 @p TLoader 를 `( *this, args… )` 로 만들어 듭니다. 적재기는 루프의 참조를 들고 리로드 콜백에서 루프를 부른다. */
        template <class TLoader, class... TArgs>
        explicit GameHostLoop( std::in_place_type_t<TLoader> /*loader*/, TArgs&&... args )
            : GameHostLoop{}
        {
            _moduleLoader = make_unique<TLoader>( *this, std::forward<TArgs>( args )... );
        }
        /** @brief 개발 계층이 만든 동적 적재기(`IHostDevLayer::makeGameModuleLoader`)를 든 루프입니다. 동적 모듈 구성에서 `initializeModuleReload` 뒤에 만든다. */
        explicit GameHostLoop( IHostDevLayer& devLayer );
        ~GameHostLoop() override;
        /** @brief 정적 링크 적재기(`StaticGameModuleLoader`)를 든 루프입니다. 배포 호스트(`HostLaunch`)와 정적 모듈 구성의 개발 계층이 같이 쓴다. */
        [[nodiscard]] static unique_ptr<GameHostLoop> makeStatic();

        GameHostLoop( const GameHostLoop& )            = delete;
        GameHostLoop& operator=( const GameHostLoop& ) = delete;

        /** @brief 호스트 모듈을 듭니다. `loadModuleLibraries` 앞에서 한 번만 부른다(에디터를 켠 실행). 호스트 모듈은 이 루프를 `IHostLoop` 로 받아 만든다. */
        void setHostModule( unique_ptr<IHostModule> hostModule );

        /**
         * @brief 호스트 모듈이 매니페스트를 읽고, 적재기가 타입 공급자 모듈(GameFramework, 키트, SWGame)의 라이브러리를 올려 그 타입을 등록합니다. 인스턴스는 만들지 않습니다.
         * @details 기동 단계 `ModuleLoadStage` 의 호스트 로더(`HostLaunch::loadModuleLibraries`)가 부릅니다. 이것이 끝나야 엔진이 씬을 읽습니다. 게임 인스턴스는 그 뒤 `initialize` 가 만듭니다.
         * @param catalog 매니페스트 번들(`Bin/Modules/<모듈>.module.json`)
         * @param resolution `catalog.resolve` 결과
         */
        [[nodiscard]] bool loadModuleLibraries( const ModuleCatalog& catalog, const ModuleResolution& resolution );
        /**
         * @brief 게임 인스턴스를 만들고 호스트 모듈(에디터)을 세웁니다 — App · 전용 서버의 기동 진입 하나입니다.
         * @details 게임이 먼저, 호스트 모듈이 나중입니다. 전용 서버는 창, RHI, 렌더 스레드, 에디터가 없고 게임은 `initialize( nullptr )`(창 없음)를 받습니다.
         * @param pRHI 활성 RHI. 주면 게임은 디바이스가 있어야 만들어지고, nullptr 이면(전용 서버) 디바이스 없이 만듭니다.
         * @param pWindow 플랫폼 창(없으면 nullptr)
         * @param pEngineRenderer 렌더러 창구(워커 비우기용, 없으면 nullptr)
         */
        [[nodiscard]] bool initialize( RHI* pRHI, GenericWindow* pWindow, IEngineRenderer* pEngineRenderer );
        /**
         * @brief 모듈 인스턴스를 종료합니다. 적재기가 앞뒤로 끼어든다(`IGameModuleLoader::onBeforeShutdown` · `onAfterShutdown` — 동적 구성은 리로드 매니저에 건 콜백을 놓는다).
         * @details 실행 파일이 이 객체를 리로드 매니저보다 먼저 지우므로, 콜백을 놓지 않으면 그 사이에 리로드가 돌 때 이미 사라진 객체를 부르게 됩니다.
         */
        void shutdown();

        /**
         * @brief 게임 인스턴스를 상태 복원 없이 내리고 활성 씬을 닫은 뒤 새로 만듭니다(`IGameRestarter` — 시나리오 체인의 단계 사이).
         * @details 활성 씬이 남아 있으면 새 인스턴스가 다시 선 인스턴스로 여겨 첫 씬을 요청하지 않는다(`GameSceneSubsystem::requestFirstScene`) — 그래서 씬을 닫는다.
         *          에디터 인스턴스는 건드리지 않는다.
         */
        [[nodiscard]] bool restartGame( const IGameRestarter::GameInstanceEndedDelegate& onInstanceEnded );
        /** @brief 호스트 범위에 걸 게임 재시작 창구입니다(`HostLaunch::addGameHostSubsystem`). 기반은 `IHostLoop` 하나라 멤버로 들어 건다. */
        IGameRestarter& getGameRestarter() { return _gameRestarter; }

        // 2) 프레임 단위 처리
        /**
         * @brief 이번 프레임의 게임플레이 활성 여부를 확정합니다. 게임 업데이트보다 먼저 부릅니다.
         * @details 고정 스텝이 여러 번 돌아도 호스트 모듈(에디터)에 다시 묻지 않도록 여기서 한 번 고정한다.
         */
        void beginFrame();
        /**
         * @brief 한 프레임의 게임 걸음입니다 — 고정 스텝 @p fixedStepCount 번(`fixedUpdateGame`) 뒤 가변 갱신(`updateGame`). 호스트(App · Server)가 이것 하나로 부른다.
         * @details 두 실행 파일이 같은 순서와 프로파일 구간(`GT.Game.fixedUpdate` · `GT.Game.update`)을 각자 적었다(언리얼 `FEngineLoop::Tick` 의 게임 틱 자리).
         */
        void updateGameFrame( StepSeconds fixedDeltaTime, uint32 fixedStepCount, GameSeconds deltaTime );
        /** @brief 게임 업데이트를 호출합니다. */
        void updateGame( GameSeconds deltaTime );
        /** @brief 물리 같은 고정 주기 게임 업데이트를 호출합니다. */
        void fixedUpdateGame( StepSeconds fixedDeltaTime );

        /** @brief 이번 프레임의 모듈 상태를 반환합니다. beginFrame 뒤에만 유효합니다. */
        const ModuleFrameState& getFrameState() const { return _frameState; }
        /** @brief 호스트 모듈(에디터)이 이번 프레임에 그려 달라고 요청한 게임 뷰와 씬 뷰 RT 입니다(`updateHostModuleUI` 가 샘플한다). 둘 다 비면 백버퍼에 바로 그립니다. */
        const FrameViewports& getViews() const { return _views; }
        // 호스트 모듈(에디터)의 프레임 지점 — App 이 프레임마다 부른다. 호스트 모듈이 없으면(배포 App · 전용 서버) 아무것도 하지 않는다.
        /** @brief 호스트 모듈의 UI 프레임을 돌리고 그 결과(뷰 RT, 씬 틱 여부, 다시 그릴 까닭)를 프레임 상태에 확정합니다. 게임 업데이트 뒤 · 페이싱 앞에 부릅니다. */
        void updateHostModuleUI();
        /** @brief 월드 틱 뒤에 호스트 모듈의 프레임을 닫습니다(에디터의 Step 소비). */
        void endHostModuleFrame();
        /** @brief 네이티브 창 이벤트를 호스트 모듈에 먼저 보냅니다. @return 호스트 모듈이 가로챘으면 true 입니다(게임 입력에 넘기지 않는다). */
        [[nodiscard]] bool processHostModuleEvent( const NativeWindowEvent& event );
        /** @brief 이번 프레임에 씬 뷰를 그리는 호스트 모듈의 카메라입니다. 호스트 모듈이 없으면 nullptr 입니다. */
        CameraComponent* getSceneViewCamera() const;
        /** @brief 이미 올린 모듈의 라이브러리 핸들입니다(`IGameModuleLoader::getLoadedModuleHandle` — 정적 링크는 빈 핸들). */
        DynamicLibraryView getLoadedModuleHandle( string_view moduleName ) const;

        /**
         * @brief 모듈 인스턴스를 안전하게 종료합니다(워커 비우기, 상태 보존, 파괴 순서).
         * @param scope 종료할 대상
         * @param bReleaseAPITable true 면 API 테이블과 타입 등록까지 해제합니다(모듈 언로드 직전). RHI 핫스왑처럼 **같은 모듈로 다시
         *        만들** 때는 false 이고, 테이블을 그대로 재사용합니다.
         * @param reason 워커를 비우는 까닭(`flushRenderWorkers`)
         * @details 종료, 핫 리로드, RHI 핫스왑이 모두 이 순서를 지켜야 합니다. 사유마다 따로 조립하면 한 곳만 고치고 나머지를
         *          빠뜨리게 됩니다.
         */
        void suspendModules( ModuleScope scope, bool bReleaseAPITable, FlushReason reason ) override;
        /**
         * @brief 렌더 워커, GPU, 태스크가 하던 일이 모두 끝날 때까지 기다립니다. 모듈을 언로드하기 전에 반드시 거치는 함수입니다.
         * @details 디바이스가 없는 RHI 도 여기에 들어옵니다(백엔드 교체 실패). 그래서 `hasDevice()` 를 먼저 확인합니다.
         *          태스크 대기가 시한을 넘기면 @p reason 이 종료가 아닐 때만 리로드 그래프를 막습니다.
         */
        void flushRenderWorkers( FlushReason reason ) override;

        /**
         * @brief 예약된 장치 교체 · 다시 만들기를 적용합니다 — 게임 · 호스트 모듈 인스턴스를 내리고(API 표는 둔다) → 렌더러가 장치를 다시 만들고 → 기동과 같은 순서(게임, 호스트 모듈)로 다시 세운다.
         * @details 순서는 `DeviceChangeSequence` 하나가 안다. 개발 구성의 백엔드 교체와 배포도 쓰는 장치 분실 재생성(`RHIDeviceLostPolicy::Recreate`)이 같은 길이다.
         *          호스트(App)가 프레임 경계에서 부른다. 쓸 장치가 없거나 모듈을 다시 세우지 못하면 @p quitRequest 에 종료를 건다. 렌더러가 없는 호스트(전용 서버)는 할 일이 없다.
         * @return 예약이 없거나 요청대로 섰으면 true 입니다(`DeviceChangeSequence::apply`).
         */
        [[nodiscard]] bool applyPendingDeviceChange( QuitRequestSubsystem& quitRequest );

        // 3) 적재기 · 호스트 모듈이 부르는 지점
        /**
         * @brief 게임 모듈이 다시 로드된 직후(또는 기동 · 장치 교체가 테이블을 다시 받을 때) 불립니다. API 를 바인딩하고 인스턴스를 만든 뒤 상태를 복원합니다.
         * @param library 새로 로드된 라이브러리. 비었으면 적재기가 든 핸들을 쓴다(정적 링크는 늘 빈 핸들).
         * @return 게임 인스턴스가 섰으면 true 입니다. 정적 링크 기동은 이 답이 곧 기동 결과다(리로드 그래프가 없어 실패를 따로 알릴 곳이 없다).
         */
        [[nodiscard]] bool onAfterGameReload( DynamicLibraryView library ) override;
        /**
         * @brief 새 게임 모듈이 리로드 직후 결함을 냈을 때 불립니다. 인스턴스와 API 테이블을 모듈을 부르지 않고 버립니다.
         * @param faultCode 예외 코드(Windows) 또는 시그널 번호(리눅스)
         */
        void onGameReloadFault( uint32 faultCode ) override;
        /**
         * @brief 리로드 배치 직전에 게임을 내립니다(게임 상태를 먼저 저장한다).
         * @return 게임 상태를 저장하지 못해 아무것도 언로드하지 않았으면 false 입니다. 그러면 리로드를 취소하고 옛 게임 모듈이 계속 돕니다.
         */
        [[nodiscard]] bool suspendGameForReload() override;
        /** @brief 리로드 그래프를 깨진 상태로 표시해 이후 리로드를 막습니다(`IGameModuleLoader::markReloadGraphBroken`). */
        void markReloadGraphBroken( const utf8* pReason ) override;
        /** @brief 게임 · 에디터 모듈이 같은 길을 쓴다(@p bGameModule 은 `fillModuleSubsystemScope` 와 같다). 계약은 `IHostLoop::relinkModuleSubsystems`. */
        void relinkModuleSubsystems( void ( *registerService )( const ISubsystemLocator* pService ), unique_ptr<SubsystemCollection>& inoutServices, bool bGameModule ) const override;
        // IHostLoop — 호스트 모듈이 부르는 지점(계약은 `Engine/Module/IHostModule.h`)
        ModuleFrameState& getMutableFrameState() override { return _frameState; }
        FrameViewports&   getMutableViews() override { return _views; }
        RHI*              getRHI() const override { return _pRHI; }
        GenericWindow*    getWindow() const override { return _pWindow; }
        void              waitRenderThreadIdle() override;

    private:
        /** @brief 칸만 비워 두는 생성자입니다. 적재기는 공개 생성자가 넣는다. */
        GameHostLoop();

        /** @brief 게임 API 테이블을 적재기에서 받아 바인딩하고 서비스 범위 · 타입을 올립니다. */
        [[nodiscard]] bool linkGameAPI( DynamicLibraryView library );
        /** @brief 호스트가 모듈에 넘기는 서비스 테이블을 채웁니다. @p bGameModule 이면 게임에 허용된 것(GameVisible)만 채웁니다. */
        void fillModuleSubsystemScope( SubsystemCollection& outScope, bool bGameModule ) const;
        /** @brief 장치를 다시 만든 뒤 게임을 다시 만듭니다. 테이블이 비었으면 모듈에서 다시 바인딩합니다. */
        [[nodiscard]] bool recreateGameInstance();
        /** @brief 호스트 서브시스템 범위를 다시 만들어 게임 모듈에 넘깁니다(게임에 허용된 것만 겁니다). */
        void relinkGameSubsystems() { relinkModuleSubsystems( _gameAPI.registerService, _gameServices, true ); }
        /** @brief 게임 인스턴스를 shutdown, destroy 하고 핸들을 비웁니다. @p bReleaseAPITable 은 `suspendModules` 와 같습니다. */
        void destroyGameInstance( bool bReleaseAPITable );
        /**
         * @brief 이미 바인딩한 API 테이블로 게임 인스턴스를 만들고 초기화합니다. 실패하면 정리한 뒤 false 를 반환합니다.
         * @note RHI 를 받은 호스트는 디바이스가 없으면 만들지 않습니다. `RHI::getDevice()` 는 널 참조를 반환하므로, 디바이스가 없는 상태에서
         *       호출하면 그 자리에서 죽습니다.
         */
        [[nodiscard]] bool createGameInstance();

        /**
         * @brief 게임이 자기 상태를 직렬화해 호스트 맡김 칸(`IModuleStateTable`, 키 `kGameStateKey`)에 맡기게 합니다(리로드 사이에 보존할 상태).
         * @details 에디터 모듈의 되돌리기 기록 · 복사 버퍼와 같은 칸이다. 넘길 길이 둘이면 비우는 규칙(다시 시작 · 결함)도 두 벌이 된다.
         * @return 게임이 직렬화를 실패로 알렸거나 맡김 칸이 없으면 false 를 반환합니다. 게임이 없거나 저장할 상태가 없으면 true 입니다.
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
        GameAPI    _gameAPI;
        GameHandle _game;
        /** @brief 게임 모듈에 넘긴 호스트 서브시스템 범위입니다(`relinkModuleSubsystems` 가 새로 만든다 — 모듈이 들고 있는 동안 산다). */
        unique_ptr<SubsystemCollection> _gameServices;

        RHI*             _pRHI;            // 소유하지 않는다.
        GenericWindow*   _pWindow;         // 소유하지 않는다.
        IEngineRenderer* _pEngineRenderer; // 소유하지 않는다.
        /**
         * @brief 프레임 경로(`beginFrame`)가 쓰는 엔진 서비스입니다. `initialize` 가 바인딩된 서비스 테이블에서 한 번 읽습니다(소유하지 않음).
         * @details 비어 있으면 그 일을 건너뜁니다. 종료 · 리로드 경로는 서비스가 이미 해제됐을 수 있어 `engine::isEveryEngineSubsystemBound()` 로 확인한 뒤 전역 조회를 씁니다.
         */
        SceneSubsystem* _pSceneManager;
        IEngineUI*      _pEngineUI;

        /** @brief 이번 프레임에 고정한 모듈 상태입니다. */
        ModuleFrameState _frameState;
        /** @brief 이번 프레임에 호스트 모듈이 요청한 뷰입니다(호스트 모듈이 없으면 늘 비어 있다). */
        FrameViewports _views;

        /** @brief 모듈 적재 방식입니다(늘 있다 — 공개 생성자가 넣는다). 호스트 모듈보다 먼저 선언해 나중에 사라진다. */
        unique_ptr<IGameModuleLoader> _moduleLoader;
        /** @brief 호스트 모듈(에디터)입니다. 없으면 기본 답을 쓴다(게임이 늘 돌고 월드는 루프가 켠다). */
        unique_ptr<IHostModule> _hostModule;

        /** @brief `restartGame` 을 `IGameRestarter` 로 내는 칸입니다. */
        class GameRestarter final : public IGameRestarter
        {
        public:
            explicit GameRestarter( GameHostLoop& loop )
                : _loop( loop ) {}
            [[nodiscard]] bool restartGame( const GameInstanceEndedDelegate& onInstanceEnded ) override { return _loop.restartGame( onInstanceEnded ); }

        private:
            GameHostLoop& _loop;
        };
        GameRestarter _gameRestarter{ *this };
    };
} // namespace sw
