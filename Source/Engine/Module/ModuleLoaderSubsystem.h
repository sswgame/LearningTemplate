/**
 * @file Engine/Module/ModuleLoaderSubsystem.h
 * @brief 호스트 범위의 모듈 라이브러리 창구입니다 — 타입 공급자 모듈을 올리는 로더와 씬이 사라진 뒤 모듈 DLL 을 내리는 훅을 호스트에게서 델리게이트로 받습니다.
 * @details App 과 Server 가 같은 모양으로 씁니다(`HostLaunch::initializeHostScope` 가 호스트 범위에 건다). 엔진의 `ModuleLoadStage` · `ModuleUnloadStage` 단계가 부모 범위에서 찾아 부르고,
 *          호스트 범위가 없으면(테스트 하네스) 건너뜁니다. 구현이 하나라 가상 창구를 두지 않고, 호스트 쪽 일(라이브러리 올리기 · 내리기)은 델리게이트로 받아 엔진이 ModuleManager 를 보지 않는다.
 *          로더는 만들 때 받고, 씬 뒤 훅은 리로드 구동기가 선 뒤에 걸 수 있다(개발 전용이라 배포는 걸지 않는다).
 *          언리얼 `FModuleManager` 가 엔진(Core) 쪽 구체 클래스 하나인 자리다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/Foundation/Macros.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Module/ModuleCatalog.h"

namespace sw
{
    /** @brief 호스트의 타입 공급자 로더입니다. 라이브러리를 올리고 타입을 등록하면 true 입니다. */
    SW_DECLARE_DELEGATE( bool, ModuleTypeLoaderDelegate, void );
} // namespace sw

namespace sw
{
    /**
     * @class ModuleLoaderSubsystem
     * @brief 호스트 범위에서 모듈 라이브러리 창구를 맡는 서브시스템입니다. 엔진의 `ModuleLoadStage` · `ModuleUnloadStage` 가 `findSubsystemFrom<ModuleLoaderSubsystem>` 로 찾습니다.
     */
    class SW_API ModuleLoaderSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(같은 범위의 다른 서브시스템이 의존 칸에 적는다). */
        static constexpr const utf8* kSubsystemName = "ModuleLoader";

        /** @brief @p moduleTypeLoader 는 타입 공급자 로더입니다. 묶이지 않았으면 올릴 것이 없습니다. */
        explicit ModuleLoaderSubsystem( ModuleTypeLoaderDelegate moduleTypeLoader );

        /** @brief 씬이 사라진 뒤 불릴 훅(모듈 DLL 내리기)을 겁니다. 엔진 범위가 종료하기 전에 겁니다. 주인은 하나다(이미 걸려 있으면 단언). */
        [[nodiscard]] Subscription registerScenesReleasedHook( Delegate<void()> hook );

        /** @brief 호스트가 해석한 모듈 목록을 받습니다(`ModuleCatalogLoader::loadAndResolve` 뒤). `isModuleActive` 가 이것을 본다. */
        void setResolution( const ModuleResolution& resolution ) { _resolution = resolution; }

        /**
         * @brief 타입 공급자 모듈(GameFramework · 키트 · 게임 모듈)을 올려 그 타입을 등록합니다. 실패하면 false 입니다.
         * @details 기동 단계 `ModuleLoadStage` 가 부릅니다. 로더가 없으면 true 입니다(배포 구성은 정적 링크라 리플렉션 단계가 이미 다 모았다).
         */
        [[nodiscard]] bool loadTypeProviders();
        /**
         * @brief 씬이 모두 사라졌고 엔진 서비스는 아직 살아 있는 지점에 불립니다 — 모듈 DLL 을 내리는 유일하게 알맞은 자리입니다.
         * @details 기동 단계 `ModuleUnloadStage` 의 종료가 부릅니다(엔진 범위 종료의 두 패스 사이). 더 일찍이면 씬이 든 컴포넌트 팩토리 델리게이트가
         *          사라진 코드를 가리키고, 더 늦으면 언로드가 쓰는 서비스와 로거가 이미 없습니다.
         */
        void onScenesReleased();
        /**
         * @brief 이 호스트가 해석한 모듈 목록에서 @p name 이 켜졌으면 true 입니다(`ModuleResolution::isActive`).
         * @details 키트 · 에디터 확장에 기대는 시나리오가 그 모듈 없는 빌드에서 건너뛰는 데 쓴다(`requiresModule`). 해석 전과 배포 구성(매니페스트가 없다)은 false 다.
         */
        [[nodiscard]] bool isModuleActive( string_view name ) const { return _resolution.isActive( name ); }

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

    private:
        ModuleTypeLoaderDelegate       _moduleTypeLoader;
        DelegateSlot<Delegate<void()>> _scenesReleasedHook;
        ModuleResolution               _resolution;
    };
} // namespace sw
