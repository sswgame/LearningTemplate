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

            /** @brief 등록된 줄을 등록 순서(우선순위 순)로 모읍니다. */
            static vector<const CommandletRegistration*> collectEntries()
            {
                const RegistrationList<const CommandletRegistration>& registrations = CommandletRegistration::getEntries();
                vector<const CommandletRegistration*>                 listTask;
                listTask.reserve( registrations.getCount() );
                for ( uint32 index = 0; index < registrations.getCount(); ++index )
                {
                    listTask.push_back( registrations.getAt( index ) );
                }
                return listTask;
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
        const RegistrationList<const CommandletRegistration>& registrations = getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            if ( registrations.getAt( index )->_pIsRequested( commandLine ) )
                return true;
        }
        return false;
    }

    ModuleOpenMode CommandletRegistration::findModuleOpenMode( const CommandLine& commandLine )
    {
        const RegistrationList<const CommandletRegistration>& registrations = getEntries(); // 우선순위 순이라 처음 청해진 것이 `selectAndRun` 이 고를 작업이다
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            if ( registrations.getAt( index )->_pIsRequested( commandLine ) )
                return registrations.getAt( index )->_moduleOpenMode;
        }
        return ModuleOpenMode::ShadowCopy;
    }

    CommandletResult CommandletRegistration::runRequested( CommandletContext& context )
    {
        return selectAndRun( CommandletInternal::collectEntries(), context, CommandletLeakBaseline::Capture );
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
        return findRequiredContent( CommandletInternal::collectEntries(), commandLine );
    }
} // namespace sw
