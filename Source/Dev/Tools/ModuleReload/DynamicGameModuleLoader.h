/**
 * @file DynamicGameModuleLoader.h
 * @brief 동적 모듈 구성의 게임 모듈 적재기입니다. 게임 호스트 루프(`GameHostLoop`)가 멤버로 들고, 라이브러리 올리기와 핫 리로드 콜백을 맡습니다.
 * @details 개발 계층(`IDevToolsModule::createGameModuleLoader`)이 핫 리로드 컨트롤러의 매니저를 넘겨 만든다. 매니저 구현이 하나(`ModuleHotReloadManager`)라 창구 없이 구체 형식을 쥔다.
 *          정적 모듈 구성(배포 · 웹 · Android 개발)은 이 폴더를 짓지 않아 `StaticGameModuleLoader` 를 쓴다. 언리얼 HotReload 가 Core `FModuleManager` 위의 Developer 모듈인 자리다.
 * @note 루프는 Engine 의 창구(`IHostLoop`)로만 본다. DevTools(Engine.Dev 칸)는 Host 칸의 `GameHostLoop` 헤더를 include 하지 않는다(층 격자).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Module/DynamicLibrary.h"

#include "Dev/Tools/ModuleReload/HotReload/IReloadableModuleClient.h"

#include "Engine/Base/Module/IGameModuleLoader.h"
#include "Engine/Base/Module/IModuleCompiler.h"
#include "Engine/System/Module/IHostModule.h"

namespace sw
{
    class ModuleHotReloadManager;

    /**
     * @class DynamicGameModuleLoader
     * @brief 게임 · 키트 · GameFramework 를 동적 라이브러리로 리로드 매니저에 올리고, 리로드 단계를 루프의 게임 콜백으로 잇습니다.
     */
    class DynamicGameModuleLoader final : public IGameModuleLoader
    {
    public:
        /**
         * @param loop 이 적재기를 든 루프입니다(리로드 콜백이 부른다).
         * @param reloadManager 핫 리로드 컨트롤러(`ModuleHotReloadController`)의 매니저입니다. 루프보다 오래 산다(엔진 종료의 씬 뒤 훅에서 내려간다).
         */
        DynamicGameModuleLoader( IHostLoop& loop, ModuleHotReloadManager& reloadManager );

        /**
         * @brief 켜진 GameFramework, 키트, SWGame 을 로드 순서대로(의존이 먼저) 리로드 매니저에 올립니다. 키트의 리로드 의존은 매니페스트의 `_listDependency` 입니다.
         * @details 게임 모듈은 라이브러리만 로드한다(타입 등록까지). 인스턴스는 `startGameInstance` 가 만든다.
         */
        [[nodiscard]] bool loadModuleLibraries( const ModuleCatalog& catalog, const ModuleResolution& resolution ) override;
        /** @brief 모듈 컴파일러와 리로드 매니저의 워커 비우기 콜백을 걸고, SWGame 의 "리로드 직후" 콜백을 한 번 돌려 게임 인스턴스를 세웁니다. */
        [[nodiscard]] bool startGameInstance() override;
        /** @brief 리로드 매니저가 든 라이브러리 핸들입니다. 없으면 빈 핸들입니다. */
        DynamicLibraryView getLoadedModuleHandle( string_view moduleName ) const override;
        /** @brief 라이브러리 심볼에서 게임 API 표를 받습니다. 새 라이브러리가 이 호스트와 다른 표로 빌드됐을 수 있어 ABI 를 대조한다. */
        [[nodiscard]] bool exportGameAPITable( DynamicLibraryView library, GameAPI& outAPI ) override;
        /** @brief 리로드 매니저가 든 @p moduleName 의 라이브러리로 타입을 올립니다(`ModuleHotReloadManager::registerModuleTypes`). */
        [[nodiscard]] bool registerModuleTypes( string_view moduleName ) override;
        /** @brief 리로드 매니저가 든 @p moduleName 의 라이브러리로 타입을 걷습니다. 라이브러리는 둔다. */
        void unregisterModuleTypes( string_view moduleName ) override;
        /** @brief 리로드 그래프를 막습니다(재시작 안내). */
        void             markReloadGraphBroken( const utf8* pReason ) override;
        IModuleCompiler* getModuleCompiler() const override { return _moduleCompiler.get(); }
        /** @brief 모듈 컴파일러를 먼저 내립니다(소멸이 도는 빌드를 취소하고 빌드 스레드를 기다린다). */
        void onBeforeShutdown() override { _moduleCompiler.reset(); }
        /**
         * @brief 리로드 매니저에 건 이 객체의 구독(모듈마다의 칸 · 배치 직전 · 비우기)을 놓습니다.
         * @details 콜백은 이 객체의 메서드를 가리키고 실행 파일은 루프를 리로드 매니저보다 먼저 지운다. 다른 쪽(서버)이 건 배치 콜백은 그쪽 수명을 따른다.
         */
        void onAfterShutdown() override { _listReloadSubscription.clear(); }

    private:
        /**
         * @brief 연쇄 교체 대상이 모두 준비된 뒤 첫 commit 직전에 불립니다. 게임 쪽 모듈(SWGame · GameFramework · 키트)이 섞여 있으면 게임을 먼저 언로드합니다.
         * @details 에디터 모듈 · 에디터 확장(`Game_EditorPlugin_*`) · 개발 기능(`DevFeature_*`)만의 배치는 게임을 건드리지 않는다. 언로드하면 다시 만들 쪽(게임 리로드 콜백)이 오지 않아
         *          게임 인스턴스가 사라지고 씬 저장이 막힌 채 남는다.
         * @return 게임 상태를 저장하지 못해 아무것도 언로드하지 않았으면 false 입니다. 그러면 리로드를 취소하고 옛 게임 모듈이 계속 돕니다.
         */
        [[nodiscard]] bool onBeforeCommitBatch( const vector<string>& listModuleName );
        /**
         * @brief 새 게임 라이브러리가 이 호스트와 같은 API 테이블로 빌드됐는지 확인합니다(ABI 버전, 지문, `exportGameAPI`). 옛 라이브러리를 언로드하기 전에 불립니다.
         * @details 여기서 거절하면 옛 게임이 그대로 돈다. 같은 검사를 옛 라이브러리를 언로드한 뒤(`GameHostLoop::onAfterGameReload`)에야 하면 거절이 곧 게임을 잃는 일이 된다.
         */
        bool isGameLibraryUsable( DynamicLibraryView library ) const;
        /**
         * @brief 키트 DLL 이 다시 로드된 직후에 불립니다. 씬이 캐시한 틱 단계를 새 DLL 의 TypeInfo 로 다시 맞추게 표시합니다.
         * @details 이 작업을 빠뜨리면 살아 있는 오브젝트가 언로드된 DLL 의 TypeInfo 를 가리킵니다.
         */
        void onAfterKitReload();

    private:
        /** @brief SWGame 의 주인 창구입니다. 리로드 단계를 루프의 게임 콜백으로 잇는다(다중 상속 대신 멤버 객체). */
        class GameReloadClient final : public IReloadableModuleClient
        {
        public:
            explicit GameReloadClient( DynamicGameModuleLoader& owner )
                : _owner( owner ) {}
            void               onBeforeReload() override { _owner._loop.suspendModules( ModuleScope::Game, true, FlushReason::Reload ); }
            void               onAfterReload( DynamicLibraryView library ) override { (void)_owner._loop.onAfterGameReload( library ); } // 실패는 그래프 깨짐으로 매니저가 본다(`runAfterReload`)
            void               onReloadFault( uint32 faultCode ) override { _owner._loop.onGameReloadFault( faultCode ); }
            [[nodiscard]] bool isLibraryUsable( DynamicLibraryView library ) override { return _owner.isGameLibraryUsable( library ); }

        private:
            DynamicGameModuleLoader& _owner;
        };
        /**
         * @brief GameFramework 키트 모듈의 주인 창구입니다(키트 모두가 하나를 같이 건다).
         * @details 키트는 API 테이블이 없어 새 라이브러리 검사는 리로드 매니저의 엔진 ABI 다이제스트 · 정적 등록자 대조로 끝난다.
         *          결함은 리로드 직후의 호스트 콜백에서만 날 수 있고 버릴 인스턴스가 없어 기록만 한다(그래프는 매니저가 막는다).
         */
        class KitReloadClient final : public IReloadableModuleClient
        {
        public:
            explicit KitReloadClient( DynamicGameModuleLoader& owner )
                : _owner( owner ) {}
            void               onBeforeReload() override { _owner._loop.suspendModules( ModuleScope::Game, true, FlushReason::Reload ); }
            void               onAfterReload( DynamicLibraryView /*library*/ ) override { _owner.onAfterKitReload(); }
            void               onReloadFault( uint32 faultCode ) override;
            [[nodiscard]] bool isLibraryUsable( DynamicLibraryView /*library*/ ) override { return true; } // 대조할 API 표가 없다 — 리로드 매니저의 prepare 가 이미 본다

        private:
            DynamicGameModuleLoader& _owner;
        };

        IHostLoop&                  _loop;          ///< 이 적재기를 든 루프(이 객체보다 오래 산다).
        ModuleHotReloadManager&     _reloadManager; ///< 소유하지 않는다(핫 리로드 컨트롤러 소유).
        GameReloadClient            _gameReloadClient{ *this };
        KitReloadClient             _kitReloadClient{ *this };
        unique_ptr<IModuleCompiler> _moduleCompiler; ///< 리로드 매니저에게서 받는다(`ModuleHotReloadManager::createModuleCompiler` — 빌드 시작 · 끝을 매니저에 알린다)
        /** @brief 게임 인스턴스와 함께 내려야 하는 모듈 이름(GameFramework · 키트, SWGame 은 이름으로 따로 본다)입니다. `loadModuleLibraries` 가 채웁니다. */
        vector<string> _listGameScopeModule;
        /** @brief 리로드 매니저에 건 이 객체의 콜백입니다. `onAfterShutdown` 이 놓고, 놓지 않았어도 이 객체와 함께 풀립니다. */
        vector<Subscription> _listReloadSubscription;
    };
} // namespace sw
