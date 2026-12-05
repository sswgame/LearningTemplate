/**
 * @file DeviceLostPolicySubsystem.cpp
 * @brief `-gv_deviceLostPolicy=<정책>` — 시나리오가 장치 분실 정책을 설정 파일 대신 고르는 개발 스위치입니다. 엔진 렌더러의 개발 입구(`IEngineRenderer::overrideDeviceLostPolicy`)에 덮는다.
 * @details 개발 도구 소스다(배포 구성은 짓지 않는다). 설정 파일을 고치지 않고 Recreate 길을 끝까지 본다(`devicerecreate.scenario.xml` 의 `<Launch variable="gv_deviceLostPolicy" value="Recreate"/>`).
 *          예전에는 백엔드 교체기가 기동 때 덮었다 — 교체와 상관없는 엔진 렌더러의 스위치라 따로 둔다. 변수는 리플렉션 enum 이라 정책이 아닌 값은 명령줄에서 거절된다.
 */
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/EngineSubsystemHost.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Presentation/IEngineRenderer.h"
#include "Engine/Renderer/EngineRenderer.h"

namespace sw
{
    /** @brief 장치 분실 정책 덮기입니다. `None` 이면 `EngineConfig::_deviceLostPolicy` 를 쓴다. */
    SW_TEST_GLOBAL_VARIABLE( RHIDeviceLostPolicy, gv_deviceLostPolicy, RHIDeviceLostPolicy::None, "장치 분실 정책 덮기 (None=EngineConfig 값, Quit, Recreate — 시나리오가 Recreate 길을 끝까지 볼 때)" );

    /**
     * @class DeviceLostPolicySubsystem
     * @brief 기동 때 `gv_deviceLostPolicy` 가 정책이면 엔진 렌더러에 덮습니다. 덮은 값은 설정 읽기(`EngineRenderer::onStartupFinished`)보다 이긴다.
     */
    class DeviceLostPolicySubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "DeviceLostPolicySubsystem";

        explicit DeviceLostPolicySubsystem( IEngineRenderer& engineRenderer )
            : _engineRenderer{ engineRenderer }
        {
        }

        SubsystemInitResult initializeSubsystem() override
        {
            if ( gv_deviceLostPolicy != RHIDeviceLostPolicy::None )
                _engineRenderer.overrideDeviceLostPolicy( gv_deviceLostPolicy );
            return SubsystemInitResult::Succeeded;
        }
        void        shutdownSubsystem() override {}
        const utf8* getSubsystemName() const override { return kSubsystemName; }
        // 엔진 렌더러를 참조로 든다 — 먼저 서고 나중에 진다.
        span<const utf8* const> getSubsystemDependencies() const override
        {
            static constexpr const utf8* kArrDependency[] = { EngineRendererSubsystem::kSubsystemName };
            return kArrDependency;
        }
        SubsystemHostMask getSubsystemHost() const override { return EngineSubsystemHost::kClient; }

    private:
        IEngineRenderer& _engineRenderer; // 소유하지 않는다 — 같은 기동 범위의 엔진 렌더러 단계가 든다
    };

    // 엔진 렌더러가 선 기동만(렌더러를 끈 기동은 엔진 렌더러가 없다).
    SW_ENGINE_SUBSYSTEM( DeviceLostPolicySubsystem, Process, Startup, ( EngineRendererSubsystem ), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        if ( build._pStartupSetup->_bDedicatedServer )
            return;
        (void)scope.emplaceSubsystem<DeviceLostPolicySubsystem>( scope.get<EngineRendererSubsystem>().getEngineRenderer() );
    } );
} // namespace sw
