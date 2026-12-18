/**
 * @file HostLaunch.h
 * @brief App · Server 가 함께 쓰는 부팅 열입니다 — 호스트 범위 · 개발 계층 · 엔진 · 게임 호스트 루프 · 호스트 서브시스템의 수명과 그 세우기 · 내리기 순서를 한 형식이 듭니다.
 * @details App · Server 가 같은 부팅 순서를 쓰고, 종료 신호 처리기 · 서버 서비스 · 창처럼 호스트별인 일은 각 호스트가 단계 사이에 처리한다.
 *          언리얼 `FEngineLoop` 처럼 게임 · 서버의 공통 초기화 순서를 한곳에서 관리한다.
 *
 *          수명 순서는 칸의 선언 순서가 그대로 가진다: 호스트 범위는 엔진보다 먼저 서서 나중에 사라지고(엔진 범위의 부모다), 개발 계층은 엔진 종료 뒤까지 산다(핫 리로드 컨트롤러가 호스트 범위에 건 것을 쥔다).
 *          호스트 서브시스템의 몸통은 호스트의 멤버를 쓰는데 이 형식은 호스트의 맨 앞 멤버다 — 그래서 `stopHostSubsystems` 를 호스트의 다른 멤버가 사라지기 전(호스트의 `shutdown`)에 반드시 부른다.
 *          기동이 중간에 실패해도 같은 길로 내린다(선 것만 내린다).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Module/IHostDevLayer.h"
#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Launch/Engine.h"
#include "Engine/Module/ModuleCatalog.h"
#include "Engine/Module/ModuleLoaderSubsystem.h"

namespace sw
{
    class GameHostLoop;
    class GenericWindow;

    /**
     * @brief 모듈 맡김 칸(`IModuleStateTable`)의 호스트 구현입니다 — 프로세스 동안 이름 붙은 바이트 묶음을 든다.
     * @details 부팅 열이 소유하고 호스트 범위에 `IModuleStateTable` 로 건다(`HostLaunch::initializeHostScope`). 엔진은 계약(`Engine/Base/Module/IModuleStateTable.h`)만 보고 이 저장소를 모른다.
     */
    class SW_MODULEMANAGER_API ModuleStateTable final : public IModuleStateTable
    {
    public:
        void               store( string_view key, vector<uint8>&& bytes ) override;
        [[nodiscard]] bool take( string_view key, vector<uint8>& outBytes ) override;

    private:
        map<string, vector<uint8>> _mapStored;
    };

    /**
     * @brief 이름 · 의존 · 시작 · 정지로 서는 호스트 서비스입니다. 서비스마다 `Subsystem` 파생 클래스를 만들지 않는다.
     * @details 몸통은 호스트 멤버를 쓰는 람다다(`HostLaunch::addDelegateHostSubsystem`). 시작이 false 를 돌려주면 기동이 멈추고, 정지는 비워 둘 수 있다.
     */
    class SW_MODULEMANAGER_API DelegateHostSubsystem final : public Subsystem
    {
    public:
        using StartDelegate = Delegate<bool()>;
        using StopDelegate  = Delegate<void()>;

        /** @param pName 프로그램 내내 사는 글(의존 선언이 이 글로 찾는다) */
        DelegateHostSubsystem( const utf8* pName, span<const utf8* const> listDependency, StartDelegate onStart, StopDelegate onStop );

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        const utf8*             getSubsystemName() const override { return _pName; }
        span<const utf8* const> getSubsystemDependencies() const override { return _listDependency; }

    private:
        const utf8*             _pName;
        span<const utf8* const> _listDependency;
        StartDelegate           _onStart;
        StopDelegate            _onStop;
    };

    /** @brief 엔진을 세운 결과입니다. */
    enum class HostEngineStart : uint8
    {
        Failed,   ///< 엔진이 서지 못했거나 헤드리스 작업이 실패했다. 호스트는 기동을 멈춘다.
        Headless, ///< 헤드리스 작업(쿠킹 등)을 마쳤다. 창 · 호스트 서브시스템을 세우지 않는다.
        Ready,    ///< 일반 기동이다. 호스트가 이어 간다.
    };

    /**
     * @class HostLaunch
     * @brief 호스트의 부팅 열입니다. 파일 머리말 참고. 호스트가 값 멤버로 든다(상속하지 않는다).
     */
    class SW_MODULEMANAGER_API HostLaunch
    {
    public:
        /** @brief 부팅 열의 할당 태그입니다(모듈 라이브러리 올리기 — `loadModuleLibraries`). 모듈 본체는 모듈 매니저가 그 종류의 태그로 건다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::EngineMisc;

        HostLaunch();
        ~HostLaunch();

        HostLaunch( const HostLaunch& )            = delete;
        HostLaunch& operator=( const HostLaunch& ) = delete;

        /**
         * @brief 호스트 범위를 세웁니다 — 개발 계층(개발 구성만)을 더하고 모듈 라이브러리 창구를 걸어 범위를 초기화합니다. 엔진을 세우기 전에 부릅니다.
         * @details 호스트가 더 넣을 서브시스템은 이 함수 전에 `getHostScope` 로 더합니다.
         * @param moduleTypeLoader 엔진의 `ModuleLoadStage` 가 부르는 호스트 로더입니다. 안에서 `loadModuleLibraries` 를 부릅니다.
         * @param pDevLayer 개발 계층입니다(호스트가 `makeHostDevLayer` 로 만든다 — 구현은 DevTools.dll). 개발 구성은 반드시 주고 배포는 nullptr 입니다.
         * @return 서지 못하면 false 입니다.
         */
        [[nodiscard]] bool initializeHostScope( ModuleTypeLoaderDelegate moduleTypeLoader, const utf8* pHostName, unique_ptr<IHostDevLayer> pDevLayer );
        /** @brief 엔진을 @p role 로 세우고 개발 도구의 프레임 훅을 붙입니다. 헤드리스 작업은 이 안에서 끝납니다. */
        [[nodiscard]] HostEngineStart initializeEngine( int32 argc, utf8* pArgv[], EngineHostRole role );
        /**
         * @brief 호스트 로더의 본체입니다 — 매니페스트를 @p targetMask 로 해석해 핫 리로드 컨트롤러를 세우고(개발 구성만), 게임 호스트 루프를 만들어 타입 공급자 모듈의 라이브러리를 올립니다.
         * @details 루프가 들 적재기 · 호스트 모듈은 구성이 정한다(`makeHostLoop`): 배포 · 정적 모듈 구성은 `StaticGameModuleLoader`, 동적 구성은 개발 계층이 만든
         *          `DynamicGameModuleLoader` 이고, @p hostKind 가 Editor 면 개발 계층이 만든 호스트 모듈 `EditorHostModule` 을 더한다. 호스트는 형식을 고르지 않는다.
         *          도구 프로그램(부하 봇)은 @p pProgram 으로 제 모듈과 의존을 준다. 그 모듈과 의존만 원본으로 올리고, 내리기는 App · Server 와 같은 씬 뒤 훅이 한다.
         */
        [[nodiscard]] bool loadModuleLibraries( uint8 targetMask, HostKind hostKind, const ProgramModule* pProgram = nullptr );
        /**
         * @brief 호스트 서브시스템 하나를 더합니다(세우지 않는다 — `startHostSubsystems` 가 의존 순서로 세운다).
         * @details 서비스는 호스트가 자기 폴더에 두는 `Subsystem` 이다. 이름 · 의존은 그 형식의 `kSubsystemName` 상수가 가리키고(철자가 틀리면 컴파일 오류),
         *          몸통은 호스트의 멤버를 쓴다 — 엔진이 호스트의 서비스 목록을 열거형 · 분기로 알지 않는다(언리얼 게임 인스턴스 서브시스템 자리).
         */
        template <class TService, class... TArgs>
        TService& addHostSubsystem( TArgs&&... args )
        {
            const ScopedMemoryTag memoryScope{ TService::kSubsystemMemoryTag };
            return _hostSubsystems.add( make_unique<TService>( std::forward<TArgs>( args )... ) );
        }
        /** @brief 람다로 서는 호스트 서비스(`DelegateHostSubsystem`) 하나를 더합니다. 세우는 일은 `startHostSubsystems` 가 의존 순서로 한다. */
        void addDelegateHostSubsystem( const utf8* pName, span<const utf8* const> listDependency, DelegateHostSubsystem::StartDelegate onStart, DelegateHostSubsystem::StopDelegate onStop )
        {
            (void)addHostSubsystem<DelegateHostSubsystem>( pName, listDependency, std::move( onStart ), std::move( onStop ) );
        }
        /** @brief 게임 호스트 서브시스템의 이름입니다. 게임 뒤에 서야 하는 호스트 서비스(개발 콘솔)가 의존으로 적는다. */
        static constexpr const utf8* kGameHostSubsystemName = "Game";
        /** @brief 개발 콘솔을 게임 호스트 서브시스템 뒤의 호스트 서비스로 더합니다(`IHostDevLayer::addConsoleHostService`). 개발 계층이 없으면(배포) 아무것도 하지 않는다. */
        void addDevConsoleHostSubsystem( HostKind hostKind );
        /**
         * @brief 게임(과 에디터) 인스턴스를 세우는 호스트 서브시스템 `Game` 을 더합니다 — App · Server 공통입니다.
         * @details 서면 게임 호스트 루프의 `initialize`(엔진의 RHI · 렌더러와 @p pWindow — 전용 서버는 모두 nullptr)를 부르고 게임 재시작 창구(`IGameRestarter`)를 호스트 범위에 건다.
         *          내릴 때 루프를 `shutdown` 하고 놓는다. 라이브러리는 `loadModuleLibraries` 가 이미 올렸다.
         * @param pWindow 플랫폼 창(없으면 nullptr — 호스트가 이것보다 오래 쥔다)
         * @param listDependency 먼저 서야 하는 호스트 서비스 이름(프로그램 내내 사는 표 — 서버의 서비스 문맥)
         */
        void addGameHostSubsystem( GenericWindow* pWindow, span<const utf8* const> listDependency );
        /**
         * @brief 더한 호스트 서브시스템을 의존 순서로 세웁니다. 서면 선 순서를 로그로 남기고, 모듈 · 게임이 모두 선 지금까지 가져간 곳이 없는 `-gv_*` 를 경고합니다.
         * @details 모든 모듈과 게임을 세운 뒤에도 남은 `-gv_*` 키는 오타이므로 경고한다. App · Server 가 같은 순서를 쓰도록 초기화 단계를 한곳에 둔다.
         * @return 하나라도 서지 못하면(모르는 의존 포함) 오류를 남기고 false 이고, 선 것은 `stopHostSubsystems` 가 내립니다.
         */
        [[nodiscard]] bool startHostSubsystems();
        /** @brief 지금 서 있는 호스트 서브시스템을 선 순서대로 `A > B > C` 로 적습니다(기동 로그 · 테스트). */
        [[nodiscard]] string describeHostSubsystemOrder() const;
        /** @brief 바뀐 모듈 라이브러리를 보고 리로드를 돌립니다(동적 모듈 구성의 개발 계층만 — 그 밖에는 아무것도 하지 않는다). 호스트가 프레임마다 씬 틱 직전에 부릅니다. */
        void updateModuleReload();

        /** @brief 호스트 서브시스템을 역순으로 내리고 게임 호스트 루프를 놓습니다 — 라이브러리를 쥔 루프는 엔진(모듈 라이브러리 종료 단계)보다 먼저 사라진다. 헤드리스 부팅 · 기동 실패면 선 것만 내립니다. */
        void stopHostSubsystems();
        /** @brief 개발 도구의 프레임 훅을 떼고 엔진을 내립니다. 엔진 범위를 내린 뒤 코어 범위(종료 누수 보고)보다 먼저 호스트 범위를 비웁니다(`Engine::shutdown`). `stopHostSubsystems` 뒤에 부릅니다. */
        void shutdownEngine();

        SubsystemCollection& getHostScope() { return _host; }
        Engine&              getEngine() { return _engine; }
        const Engine&        getEngine() const { return _engine; }
        /**
         * @brief 개발 계층입니다. 배포는 상수 nullptr 이다(`build::kShipping`) — 호스트의 `if ( pDevLayer != nullptr )` 갈래가 배포에서 버려져 개발 계층을 부르는 코드가 남지 않는다.
         */
        IHostDevLayer* getDevLayer() const
        {
            if constexpr ( build::kShipping )
                return nullptr;
            else
                return _pDevLayer.get();
        }
        /** @brief 게임 호스트 루프입니다. 호스트 로더가 돌기 전과 `stopHostSubsystems` 뒤에는 nullptr 입니다. */
        GameHostLoop* getHostLoop() const { return _hostLoop.get(); }

    private:
        /**
         * @brief 이 구성의 게임 호스트 루프를 만듭니다(`initializeModuleReload` 뒤에). 적재기 · 호스트 모듈을 고르는 곳은 여기 하나다.
         * @return 만들 수 없으면(정적 구성 · 전용 서버의 `-EnableEditor`) nullptr 입니다. 이유는 개발 계층이 남긴다. 기동 실패다.
         */
        [[nodiscard]] unique_ptr<GameHostLoop> makeHostLoop( HostKind hostKind );

    private:
        /**
         * @brief 호스트 범위입니다 — 엔진 범위의 부모입니다.
         * @details 모듈 라이브러리 창구(엔진의 `ModuleLoadStage` · `ModuleUnloadStage` 단계가 찾아 부른다)를 듭니다. 개발 도구는 이 범위에 호스트가 직접 넣습니다(호스트 종류 비트를 두지 않는다).
         */
        SubsystemCollection _host;
        /** @brief 호스트 범위의 모듈 라이브러리 창구입니다(`_host` 소유 — 빌려 쓴다). */
        ModuleLoaderSubsystem* _pModuleLoader;
        /** @brief 모듈이 리로드 · 인스턴스 재생성 사이에 데이터를 맡기는 칸입니다(편집기의 되돌리기 기록 · 선택, 키트의 실행 상태). 호스트 범위에 `IModuleStateTable` 로 건다. */
        ModuleStateTable _stateStore;
        /** @brief 개발 계층입니다. 멤버 선언 순서로 엔진보다 나중에 해제됩니다. */
        unique_ptr<IHostDevLayer> _pDevLayer;
        Engine                    _engine;
        unique_ptr<GameHostLoop>  _hostLoop;
        /** @brief 모듈 매니페스트(`Bin/Modules`)와 그 해석입니다. 무엇을 어떤 순서로 로드할지 정합니다(개발 구성). */
        ModuleCatalog    _moduleCatalog;
        ModuleResolution _moduleResolution;
        /** @brief 엔진 뒤에 서고 엔진 앞에 내려가는 호스트 서브시스템입니다. 순서는 각 서비스 형식의 의존 선언이 정한다. */
        SubsystemCollection _hostSubsystems;
    };
} // namespace sw
