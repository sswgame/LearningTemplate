/**
 * @file HeadlessSubsystem.cpp
 * @brief 기동 순서의 Headless 자리입니다 — 명령줄의 헤드리스 작업(도움말, 개발 구성은 셰이더 · 씬 쿠킹, 리플렉션 문서, 리타깃 베이크, 립싱크, 에디터 모듈 작업의 헤드리스 기동)을 돌립니다.
 * @details 작업이 있었으면 `SkipDependents` 라 이것에 기대는 단계(창 · RHI · 렌더러 · 플레이어 설정 · 글꼴)가 서지 않는다. 결과는 호스트가 준 상태
 *          (`CommandletState`)에 적는다 — 엔진 루프가 `isHeadless` · `hasCommandletFailed` 로 내보낸다. 작업은 `CommandletRegistration` 줄로 오르고(`Engine/Base/CommandletRegistration.h`), 이 단계는 고르고 돌리기만 한다.
 *          모든 타입 공급자가 등록을 끝낸 뒤(ModuleLoadStage)라 쿠킹이 게임 · 킷의 컴포넌트 타입을 안다. 글꼴 · 사용자 설정 · RHI 는 낮은 층이라 이 이름을 모르므로
 *          역방향 의존으로 적는다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/CommandletRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/Platform/Window/SplashSubsystem.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettingsSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/RHIInitResult.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/System/Module/ModuleLoadPhaseSubsystem.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    /**
     * @class HeadlessSubsystem
     * @brief 명령줄의 헤드리스 작업을 돌리는 서브시스템입니다.
     */
    class HeadlessSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Headless", MemoryTag::EngineMisc );
        SW_SUBSYSTEM_SLOT( HeadlessSubsystem, Optional, ScopeOnly );

        /** @brief @p outState 에 결과를 적습니다(호스트 소유 — 이것보다 오래 산다). @p host 가 `EngineSubsystemHost::kServer` 면 클라이언트 작업을 거절합니다. */
        HeadlessSubsystem( SubsystemHostMask host, CommandletState& outState );

        SubsystemInitResult     initializeSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;
        span<const utf8* const> getSubsystemDependents() const override;

    private:
        CommandletState&  _state;
        SubsystemHostMask _host;
    };

    namespace
    {
        struct HeadlessSubsystemInternal
        {
            static bool isHelpRequested( const CommandLine& commandLine ) { return commandLine.isFlagGiven( CommandLineArgument::HELP ); }

            /** @brief `-help` — 받는 인자 목록을 표준 출력에 찍고 끝낸다(창 · 렌더러를 세우지 않는다). */
            static bool runHelpTask( CommandletRegistration::Context& context )
            {
                // 로거를 거치지 않는다 — 도움말은 로그 줄(시각 · 범주 머리)이 아니라 그대로 읽을 글이고, 로그 수준을 낮춘 실행에서도 나와야 한다.
                if ( Process::writeStandardOutput( context._commandLine.makeUsageText() ) == false )
                {
                    SW_LOG_ERROR_ID( "Headless.CouldNotWriteHelp", "Could not write the -help text to standard output" );
                    return false;
                }
                return true;
            }
        };
    } // namespace

    // 배포에도 있는 헤드리스 작업. 쿠킹 · 테스트 · 문서 · 에디터 모듈 작업 같은 개발 작업은 DevTools 가 자기 자리에서 올린다(`Dev/Tools/Cook/CookCommandlets.cpp` · `Dev/Tools/Diagnostics/DevCommandlets.cpp` ·
    // `Dev/Tools/Host/EditorModuleHeadlessSession.cpp`).
    using HeadlessInternal = HeadlessSubsystemInternal;
    SW_STATIC_REGISTRATION( CommandletRegistration, help, "Help", CommandletPriority::kHelp, SubsystemHostMask::All, ModuleOpenMode::Direct, CommandletContent::Any, &HeadlessInternal::isHelpRequested, &HeadlessInternal::runHelpTask );

    HeadlessSubsystem::HeadlessSubsystem( SubsystemHostMask host, CommandletState& outState )
        : _state{ outState }
        , _host{ host }
    {
    }

    SubsystemInitResult HeadlessSubsystem::initializeSubsystem()
    {
        // 작업(테스트 · 쿠킹 · 도구)의 조회는 이 서브시스템의 의존이 아니다 — 초기화 조회 검사에서 뺀다(`SubsystemCollection::ScopedHostedCommandlet`).
        const SubsystemCollection::ScopedHostedCommandlet hostedTask;
        // 작업 하나가 돌았거나 거절됐으면 이 단계에 기대는 단계(창 · RHI · 렌더러)를 건너뛴다. 고르는 규칙은 `CommandletRegistration::selectAndRun`.
        CommandletRegistration::Context context{ engine::EngineScopeUtil::getSubsystem<CommandLine>(), _state, _host };
        const CommandletSelection       result = CommandletRegistration::runRequested( context );
        return result == CommandletSelection::NotRequested ? SubsystemInitResult::Succeeded : SubsystemInitResult::SkipDependents;
    }

    span<const utf8* const> HeadlessSubsystem::getSubsystemDependencies() const
    {
        // 2D 렌더 설정은 씬 쿠킹의 컴포넌트 검증(정렬 레이어 이름)이 읽는다.
        static constexpr const utf8* kArrDependency[] = { EngineDefaultAssetsSubsystem::kSubsystemName, ModuleLoadPhaseSubsystem::kSubsystemName, Render2DSettingsSubsystem::kSubsystemName,
                                                          SceneSubsystem::kSubsystemName, ShaderCacheSubsystem::kSubsystemName };
        return kArrDependency;
    }

    span<const utf8* const> HeadlessSubsystem::getSubsystemDependents() const
    {
        // 스플래시도 막는다 — 창을 띄우지 않는 작업(단위 테스트 · 쿠킹 · 백엔드마다 시나리오를 자식으로 돌리는 조정 프로세스)에 스플래시가 서면 작업 내내 갱신되지 않은 채 떠 있었다.
        static constexpr const utf8* kArrDependent[] = { FontSubsystem::kSubsystemName, kRHISubsystemName, UserSettingsSubsystem::kSubsystemName, SplashSubsystem::kSubsystemName };
        return kArrDependent;
    }

    // 헤드리스 작업(셰이더 · 씬 쿠킹, 임포트)이면 그에 기대는 단계(창 · RHI · 렌더러)를 건너뛴다 — 결과는 호스트가 준 상태에 적는다.
    SW_ENGINE_SUBSYSTEM( HeadlessSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& build )
    {
        (void)scope.emplaceSubsystem<HeadlessSubsystem>( build._host, build._pStartupContext->_headlessState );
    } );
} // namespace sw
