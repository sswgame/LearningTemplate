/**
 * @file DevTools/Host/DevToolsHostBinding.h
 * @brief 호스트(App · Server)의 개발 도구 연결 — 개발 도구 호스트(`DevToolsHostSubsystem`)를 호스트 범위에 더하고, 엔진 기동 확장 · 프레임 훅 · 개발 콘솔을 겁니다.
 * @details 개발 도구(DevTools.dll)에만 있다 — 배포는 DevTools 를 짓지 않는다. 호스트는 개발 계층(`IHostDevLayer`)으로 닿고, 같은 순서로 부른다 — `addToHostScope`(호스트 범위를 세울 때) →
 *          `attachFrameHooks`(엔진 기동 뒤) → `startConsole` / `stopConsole`(개발 계층이 더하는 App 의 호스트 서비스 `DevConsole`) → `detach`(엔진 종료 앞).
 *          리로드 단축키는 리로드 구동기(`ModuleReloadDriver::pollReloadActions`), 백엔드 교체 · 장치 제거 시험은 기동 단계 서브시스템 `RHIBackendSwitchSubsystem`(`DevTools/Client/Render`)가 든다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

#include "Host/ModuleManager/Host/IHostDevLayer.h"

namespace sw
{
    class DevToolsHostSubsystem;
    class Engine;
    class FileChangeWatcher;
    class SubsystemCollection;

    /**
     * @class DevToolsHostBinding
     * @brief 호스트의 개발 도구 연결입니다. 파일 머리말 참고.
     */
    class DevToolsHostBinding
    {
    public:
        DevToolsHostBinding() = default;

        /** @brief 개발 도구 호스트를 호스트 범위에 더하고 엔진 기동 확장 · 콘텐츠 폴더 감시(`IContentFolderWatch`)를 겁니다. 엔진을 세우기 전에 부릅니다. */
        void addToHostScope( SubsystemCollection& host, Engine& engine, FileChangeWatcher& fileWatch );
        /** @brief 엔진이 선 뒤 개발 도구의 프레임 훅(씬 틱 뒤 HUD · 콘솔, 프레임 끝에 셰이더 재컴파일 · 단축키 · 설정 리로드)을 붙입니다. */
        void attachFrameHooks( Engine& engine );
        /** @brief 개발 콘솔을 세웁니다(App 의 호스트 서브시스템 `DevConsole`). */
        void startConsole( HostKind hostKind );
        /** @brief 개발 콘솔을 내립니다(App 의 호스트 서브시스템 `DevConsole`). */
        void stopConsole();
        /** @brief 개발 도구의 프레임 훅을 뗍니다. 개발 도구는 엔진 서비스를 빌려 쓰므로 엔진 종료 앞에 부릅니다. */
        void detach();

    private:
        DevToolsHostSubsystem* _pDevTools = nullptr; ///< 호스트 범위의 개발 도구(`host` 소유 — 빌려 쓴다)
        Subscription           _frameSubscription;   ///< 개발 도구의 프레임 관찰 구독
    };
} // namespace sw
