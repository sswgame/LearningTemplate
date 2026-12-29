#include "pch.h"

#include "Engine/System/Launch/HeadlessSubsystem.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Subsystem/SubsystemCollection.h"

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
    namespace
    {
        struct HeadlessSubsystemInternal
        {
            static bool isHelpRequested( const CommandLine& commandLine ) { return commandLine.isFlagGiven( CommandLineArgument::HELP ); }

            /** @brief `-help` — 받는 인자 목록을 표준 출력에 찍고 끝낸다(창 · 렌더러를 세우지 않는다). */
            static bool runHelpTask( CommandletContext& context )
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
    SW_COMMANDLET( help, "Help", CommandletPriority::kHelp, SubsystemHostMask::All, Direct, Any, &HeadlessInternal::isHelpRequested, &HeadlessInternal::runHelpTask );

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
        CommandletContext         context{ engine::EngineScopeUtil::getSubsystem<CommandLine>(), _state, _host };
        const CommandletSelection result = CommandletRegistration::runRequested( context );
        return result == CommandletSelection::NotRequested ? SubsystemInitResult::Succeeded : SubsystemInitResult::SkipDependents;
    }

    span<const utf8* const> HeadlessSubsystem::getSubsystemDependencies() const
    {
        // 2D 렌더 설정은 씬 쿠킹의 컴포넌트 검증(정렬 레이어 이름)이 읽는다.
        static constexpr const utf8* kDependencies[] = { EngineDefaultAssetsSubsystem::kSubsystemName, ModuleLoadPhaseSubsystem::kSubsystemName, Render2DSettingsSubsystem::kSubsystemName,
                                                         SceneSubsystem::kSubsystemName, ShaderCacheSubsystem::kSubsystemName };
        return kDependencies;
    }

    span<const utf8* const> HeadlessSubsystem::getSubsystemDependents() const
    {
        // 스플래시도 막는다 — 창을 띄우지 않는 작업(단위 테스트 · 쿠킹 · 백엔드마다 시나리오를 자식으로 돌리는 조정 프로세스)에 스플래시가 서면 작업 내내 갱신되지 않은 채 떠 있었다.
        static constexpr const utf8* kDependentArray[] = { FontSubsystem::kSubsystemName, kRHISubsystemName, UserSettingsSubsystem::kSubsystemName, SplashSubsystem::kSubsystemName };
        return kDependentArray;
    }

    // 헤드리스 작업(셰이더 · 씬 쿠킹, 임포트)이면 그에 기대는 단계(창 · RHI · 렌더러)를 건너뛴다 — 결과는 호스트가 준 상태에 적는다.
    SW_ENGINE_SUBSYSTEM( HeadlessSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& build )
    {
        (void)scope.emplaceSubsystem<HeadlessSubsystem>( build._host, build._pStartupContext->_headlessState );
    } );
} // namespace sw
