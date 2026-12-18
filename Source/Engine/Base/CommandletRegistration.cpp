#include "pch.h"

#include "Engine/Base/CommandletRegistration.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    namespace
    {
        struct CommandletInternal
        {
            /** @brief @p host 가 @p thisHost 를 포함하면 true 입니다. */
            static constexpr bool includesHost( CommandletHost host, CommandletHost thisHost )
            {
                return ( static_cast<uint8>( host ) & static_cast<uint8>( thisHost ) ) != 0;
            }

            /** @brief @p commandLine 이 청한 등록 작업 가운데 우선순위가 가장 앞선 것입니다(`selectAndRun` 이 고를 것). 없으면 nullptr 입니다. */
            static const CommandletRegistration* findFirstRequested( const CommandLine& commandLine )
            {
                for ( const CommandletRegistration* pTask : CommandletRegistration::getEntries().getItems() )
                {
                    if ( pTask->_pIsRequested( commandLine ) )
                        return pTask;
                }
                return nullptr;
            }
        };
    } // namespace

    CommandletState::CommandletState()
        : _bFailed{ SW_FALSE }
        , _failureExitCode{ kNoExitCode }
        , _bHeadless{ SW_FALSE }
    {
    }
} // namespace sw

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( CommandletRegistration::getEntries, const CommandletRegistration, "CommandletRegistry", RegistrationOrder::ByOrderThenName, true )

    CommandletResult CommandletRegistration::selectAndRun( span<const CommandletRegistration* const> listRegistration, CommandletContext& context, CommandletLeakBaseline leakBaseline )
    {
        const auto enterHeadless = [&context, leakBaseline]
        {
            if ( leakBaseline == CommandletLeakBaseline::Capture )
                context._state.enterHeadless();
            else
                context._state.markHeadless();
        };
        const CommandletHost          thisHost = context._bDedicatedServer ? CommandletHost::DedicatedServer : CommandletHost::Client;
        const CommandletRegistration* pChosen  = nullptr;
        for ( const CommandletRegistration* pTask : listRegistration )
        {
            if ( pTask->_pIsRequested( context._commandLine ) == false )
                continue;
            // 이 호스트에서 돌지 않는 작업이 하나라도 청해졌으면 다른 작업도 돌리지 않는다 — 우선순위가 앞선 작업만 돌고 나머지가 조용히 버려지지 않게.
            if ( CommandletInternal::includesHost( pTask->_host, thisHost ) == false )
            {
                SW_LOG_ERROR_ID( "Headless.CommandletWrongHost", "Headless task '%#' runs in the %#, not in this host", pTask->_pName,
                                 thisHost == CommandletHost::DedicatedServer ? "client build (App)" : "dedicated server" );
                enterHeadless();
                context._state._bFailed = SW_TRUE;
                return CommandletResult::Rejected;
            }
            if ( pChosen == nullptr )
                pChosen = pTask;
        }
        if ( pChosen == nullptr )
            return CommandletResult::NotRequested;
        enterHeadless();
        if ( pChosen->_pRun( context ) == false )
            context._state._bFailed = SW_TRUE;
        return CommandletResult::Ran;
    }

    bool CommandletRegistration::isAnyRequested( const CommandLine& commandLine )
    {
        return CommandletInternal::findFirstRequested( commandLine ) != nullptr;
    }

    ModuleOpenMode CommandletRegistration::findModuleOpenMode( const CommandLine& commandLine )
    {
        const CommandletRegistration* pTask = CommandletInternal::findFirstRequested( commandLine );
        return pTask != nullptr ? pTask->_moduleOpenMode : ModuleOpenMode::ShadowCopy;
    }

    CommandletResult CommandletRegistration::runRequested( CommandletContext& context )
    {
        // 고르는 동안만 목록을 본다 — 고른 작업이 돌며 모듈을 올려도 `selectAndRun` 은 그 뒤로 목록을 읽지 않는다.
        return selectAndRun( getEntries().getItems(), context, CommandletLeakBaseline::Capture );
    }

    CommandletContent CommandletRegistration::findRequiredContent( span<const CommandletRegistration* const> listRegistration, const CommandLine& commandLine )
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
        return findRequiredContent( getEntries().getItems(), commandLine );
    }
} // namespace sw
