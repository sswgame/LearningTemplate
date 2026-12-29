/**
 * @file SplashSubsystem.h
 * @brief 기동 초기(에셋 · 헤드리스 판정 직후, RHI 디바이스 생성 앞)에 스플래시 창을 띄우는 기동 단계입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Platform/Window/SplashWindow.h"

namespace sw
{
    /**
     * @class SplashSubsystem
     * @brief 스플래시 창(`SplashWindow`)을 기동 초기에 띄웁니다. 진행 표시와 닫기는 호스트(App)가 기동 끝에 한다(`getSplash`).
     * @details 스플래시 이미지는 에셋(`EngineConfig::_splashImage`)이라 에셋 시스템 뒤에 선다 — 예전에는 App 이 엔진 초기화(RHI 디바이스 생성 포함, 수 초)를 다 기다린 뒤에
     *          띄워 그동안 화면에 아무것도 없었다. 헤드리스 판정(`HeadlessSubsystem`) 뒤에도 서서, 창을 띄우지 않는 작업(단위 테스트 · 쿠킹 · 백엔드마다 시나리오를
     *          돌리는 조정 프로세스)이면 그 단계가 막아 서지 않는다. RHI 디바이스 생성(기동의 대부분)보다는 앞이다(언리얼은 실행 직후 스플래시를 띄운다).
     *          무인 실행(-unattended)도 띄우지 않는다(보는 사람이 없다). 호스트가 닫지 못하고 기동이 실패하면 종료가 닫는다.
     */
    class SW_API SplashSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "Splash", MemoryTag::EngineMisc );
        SW_SUBSYSTEM_SLOT( SplashSubsystem, Optional, ScopeOnly );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient; ///< 전용 서버는 창을 두지 않는다(등록 줄이 읽는다)

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override { _pSplash->dismiss(); }
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 스플래시 창입니다. 띄우지 않았으면 빈 창이라 갱신 · 닫기가 값만 바꾼다(`SplashWindow`). */
        SplashWindow& getSplash() { return *_pSplash; }

    private:
        unique_ptr<SplashWindow> _pSplash{ make_unique<SplashWindow>() }; ///< 띄우기 전과 띄우지 못한 세션은 빈 창(기반)이다
    };
} // namespace sw
