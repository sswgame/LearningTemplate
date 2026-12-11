/**
 * @file IGameModuleLoader.h
 * @brief 게임 호스트 루프(`GameHostLoop`)가 멤버로 드는 게임 모듈 적재 방식의 창구 `IGameModuleLoader` 입니다.
 * @details 구현은 둘이다. 정적 링크 구성(배포 · 웹 · Android 개발)은 `StaticGameModuleLoader`(이 폴더), 동적 모듈 구성은 리로드 매니저를 쥔 `DynamicGameModuleLoader`
 *          (DevTools 의 `Dev/Tools/ModuleReload`)다. 루프는 적재 방식을 상속으로 갈아 끼우지 않고 이 창구 하나로 부른다(언리얼 `IS_MONOLITHIC` 과 `FModuleManager` 의 자리).
 *          적재기는 루프의 참조를 생성 인자로 받아(`GameHostLoop` 의 생성자) 리로드 콜백에서 루프를 부른다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Module/DynamicLibrary.h"

namespace sw
{
    struct GameAPI;
    struct ModuleResolution;

    class IModuleCompiler;
    class ModuleCatalog;

    /**
     * @class IGameModuleLoader
     * @brief 게임 · 키트 · GameFramework 모듈을 올리고 그 API 표와 타입 등록을 루프에 잇습니다. 루프가 소유하고 게임 스레드에서만 부른다.
     */
    class IGameModuleLoader
    {
    public:
        virtual ~IGameModuleLoader() = default;

        /**
         * @brief 타입 공급자 모듈(GameFramework, 키트, SWGame)의 라이브러리를 올려 그 타입을 등록합니다. 인스턴스는 만들지 않는다.
         * @details 기동 단계 `ModuleLoadStage` 의 호스트 로더(`HostLaunch::loadModuleLibraries`)가 루프를 거쳐 부른다. 정적 링크는 올릴 것이 없다
         *          (타입은 리플렉션 단계가 이미 모았고, 무엇을 링크할지는 CMake 가 같은 매니페스트로 정했다).
         */
        [[nodiscard]] virtual bool loadModuleLibraries( const ModuleCatalog& catalog, const ModuleResolution& resolution ) = 0;
        /**
         * @brief 게임 인스턴스를 세웁니다(`GameHostLoop::initialize` 의 게임 몫). 정적 링크는 링크된 표로 바로, 동적 구성은 리로드 매니저의 "리로드 직후" 콜백으로 세운다.
         * @return 세우지 못하면 false 입니다.
         */
        [[nodiscard]] virtual bool startGameInstance() = 0;
        /** @brief 이미 올린 모듈 @p moduleName 의 라이브러리 핸들입니다. 정적 링크에는 "올린 모듈" 이 없어 빈 핸들이다. */
        virtual DynamicLibraryView getLoadedModuleHandle( string_view moduleName ) const = 0;
        /**
         * @brief 게임 API 표를 받습니다. 동적 구성은 @p library 의 심볼(ABI 대조 포함), 정적 링크는 링크된 `exportGameAPI` 다.
         * @return 받지 못하면 false 이고 @p outAPI 는 빈 표입니다.
         */
        [[nodiscard]] virtual bool exportGameAPITable( DynamicLibraryView library, GameAPI& outAPI ) = 0;
        /**
         * @brief 모듈 @p moduleName 의 타입 · 전역 변수 · 모듈 서브시스템 · 등록 줄을 올립니다. API 표를 받은 뒤 인스턴스를 만들기 전에 부른다.
         * @details 정적 링크는 할 일이 없다(리플렉션 단계가 링크된 모든 등록자를 올렸다 — `engine::registerHostLibraryTypes`). 동적 구성은 리로드 매니저가 든 라이브러리로 올린다.
         * @return 올리지 못했으면 false 입니다.
         */
        [[nodiscard]] virtual bool registerModuleTypes( string_view moduleName ) = 0;
        /** @brief `registerModuleTypes` 의 짝입니다. 인스턴스를 부순 뒤 서비스를 떼기 전에 부른다(`ModuleInstanceUtil::destroyInstance`). */
        virtual void unregisterModuleTypes( string_view moduleName ) = 0;
        /** @brief 리로드 그래프를 깨진 상태로 표시해 이후 리로드를 막습니다. 리로드가 없는 정적 링크는 할 일이 없다. */
        virtual void markReloadGraphBroken( const utf8* pReason ) = 0;
        /** @brief 모듈 컴파일러입니다(동적 구성만 만든다). 에디터 모듈의 서비스 범위에 `IModuleCompiler` 로 건다. 없으면 nullptr 입니다. */
        virtual IModuleCompiler* getModuleCompiler() const = 0;

        /** @brief 루프가 모듈 인스턴스를 내리기 앞에서 부릅니다. 동적 구성은 모듈 컴파일러를 먼저 내린다(도는 빌드를 기다린다). */
        virtual void onBeforeShutdown() = 0;
        /** @brief 루프가 모듈 인스턴스를 내린 뒤에 부릅니다. 동적 구성은 리로드 매니저에 건 콜백을 놓는다(루프가 리로드 매니저보다 먼저 사라진다). */
        virtual void onAfterShutdown() = 0;
    };
} // namespace sw
