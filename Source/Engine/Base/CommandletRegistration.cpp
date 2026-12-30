#include "pch.h"

#include "Engine/Base/CommandletRegistration.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    namespace
    {
        /** @brief @p commandLine 이 청한 등록 작업 가운데 우선순위가 가장 앞선 것입니다(`selectAndRun` 이 고를 것). 없으면 nullptr 입니다. */
        const CommandletRegistration* findFirstRequested( const CommandLine& commandLine )
        {
            for ( const CommandletRegistration* pTask : CommandletRegistration::getEntries().getItems() )
            {
                if ( pTask->_pIsRequested( commandLine ) )
                    return pTask;
            }
            return nullptr;
        }
    } // namespace

    CommandletState::CommandletState()
        : _failureExitCode{}
        , _bFailed{ SW_FALSE }
        , _bHeadless{ SW_FALSE }
    {
    }

    SW_DEFINE_REGISTRY( CommandletRegistration::getEntries, RegistrationList<const CommandletRegistration>, RegistrationOrder::ByOrderThenName )

    CommandletSelection CommandletRegistration::selectAndRun( span<const CommandletRegistration* const> listRegistration, Context& context, CommandletLeakBaseline leakBaseline )
    {
        const auto enterHeadless = [&context, leakBaseline]
        {
            if ( leakBaseline == CommandletLeakBaseline::Capture )
                context._state.enterHeadless( engine::EngineScopeUtil::findSubsystem<MemoryProfiler>() );
            else
                context._state.markHeadless();
        };
        const SubsystemHostMask       thisHost = context._host;
        const CommandletRegistration* pChosen  = nullptr;
        for ( const CommandletRegistration* pTask : listRegistration )
        {
            if ( pTask->_pIsRequested( context._commandLine ) == false )
                continue;
            // 이 호스트에서 돌지 않는 작업이 하나라도 청해졌으면 다른 작업도 돌리지 않는다 — 우선순위가 앞선 작업만 돌고 나머지가 조용히 버려지지 않게.
            if ( Subsystem::overlapsHostMask( pTask->_host, thisHost ) == false )
            {
                SW_LOG_ERROR_ID( "Headless.CommandletWrongHost", "Headless task '%#' runs in the %#, not in this host", pTask->_pName,
                                 thisHost == EngineSubsystemHost::kServer ? "client build (App)" : "dedicated server" );
                enterHeadless();
                context._state._bFailed = SW_TRUE;
                return CommandletSelection::Rejected;
            }
            if ( pChosen == nullptr )
                pChosen = pTask;
        }
        if ( pChosen == nullptr )
            return CommandletSelection::NotRequested;
        enterHeadless();
        if ( pChosen->_pRun( context ) == false )
            context._state._bFailed = SW_TRUE;
        return CommandletSelection::Ran;
    }

    bool CommandletRegistration::isAnyRequested( const CommandLine& commandLine )
    {
        return findFirstRequested( commandLine ) != nullptr;
    }

    ModuleOpenMode CommandletRegistration::findModuleOpenMode( const CommandLine& commandLine )
    {
        const CommandletRegistration* pTask = findFirstRequested( commandLine );
        return pTask != nullptr ? pTask->_moduleOpenMode : ModuleOpenMode::ShadowCopy;
    }

    CommandletSelection CommandletRegistration::runRequested( Context& context )
    {
        // 고르는 동안만 목록을 본다 — 고른 작업이 돌며 모듈을 올려도 `selectAndRun` 은 그 뒤로 목록을 읽지 않는다.
        return selectAndRun( getEntries().getItems(), context, CommandletLeakBaseline::Capture );
    }

    CommandletSelection CommandletRegistration::runRequestedOnCoreScope( Context& context, MemoryProfiler* pMemoryProfiler )
    {
        const CommandletRegistration* pTask = findFirstRequested( context._commandLine );
        if ( pTask == nullptr || pTask->_stage != CommandletStage::CoreScope )
            return CommandletSelection::NotRequested;
        context._state.enterHeadless( pMemoryProfiler ); // 여기서 먼저 잡는다 — `selectAndRun` 은 빈 칸에서 프로파일러를 찾는다
        return runRequested( context );
    }

    CommandletContent CommandletRegistration::findRequiredContentIn( span<const CommandletRegistration* const> listRegistration, const CommandLine& commandLine )
    {
        for ( const CommandletRegistration* pTask : listRegistration )
        {
            if ( pTask->_content == CommandletContent::Source && pTask->_pIsRequested( commandLine ) )
                return CommandletContent::Source;
        }
        return CommandletContent::Any;
    }

    CommandletContent CommandletRegistration::findRequiredContent( const CommandLine& commandLine )
    {
        return findRequiredContentIn( getEntries().getItems(), commandLine );
    }
} // namespace sw
