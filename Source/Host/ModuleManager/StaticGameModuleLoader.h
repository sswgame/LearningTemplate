/**
 * @file StaticGameModuleLoader.h
 * @brief 정적 링크 구성(배포 · 웹 · Android 개발)의 게임 모듈 적재기입니다. 모듈이 실행 파일에 링크돼 올릴 라이브러리 · 리로드 매니저 · 모듈 컴파일러가 없다.
 * @details 배포 호스트(`HostLaunch::loadModuleLibraries`)와 정적 구성의 개발 계층(`IHostDevLayer::makeHostLoop`)이 만든다.
 *          게임 API 는 링크된 `exportGameAPI` 이고 그 함수는 정적 구성에만 있어 `exportGameAPITable` 만 `SW_WITH_DYNAMIC_MODULES` 로 가른다.
 */
#pragma once
#include "Host/ModuleManager/IGameModuleLoader.h"
#include "Host/ModuleManager/ModuleManagerAPI.h"

namespace sw
{
    class GameHostLoop;

    /**
     * @class StaticGameModuleLoader
     * @brief 링크된 게임 표로 인스턴스를 세우고, 종료 때 그 모듈 이름의 타입 등록을 걷습니다.
     */
    class SW_MODULEMANAGER_API StaticGameModuleLoader final : public IGameModuleLoader
    {
    public:
        explicit StaticGameModuleLoader( GameHostLoop& loop );

        [[nodiscard]] bool loadModuleLibraries( const ModuleCatalog& catalog, const ModuleResolution& resolution ) override;
        [[nodiscard]] bool startGameInstance() override;
        DynamicLibraryView getLoadedModuleHandle( string_view moduleName ) const override;
        [[nodiscard]] bool exportGameAPITable( DynamicLibraryView library, GameAPI& outAPI ) override;
        [[nodiscard]] bool registerModuleTypes( string_view moduleName ) override;
        /**
         * @brief 레지스트리에서 그 이름의 타입을 걷습니다. 링크된 타입도 제 모듈 이름으로 올랐다.
         * @details 걷지 않으면 게임 모듈이 건 캐시가 에셋 매니저 종료까지 남아 "still registered" 경고가 난다.
         */
        void             unregisterModuleTypes( string_view moduleName ) override;
        void             markReloadGraphBroken( const utf8* pReason ) override;
        IModuleCompiler* getModuleCompiler() const override { return nullptr; }
        void             onBeforeShutdown() override {}
        void             onAfterShutdown() override {}

    private:
        GameHostLoop& _loop; ///< 이 적재기를 소유한 루프
    };
} // namespace sw
