/**
 * @file OnlineSessionSubsystemDevCommands.cpp
 * @brief 온라인 세션의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details `online.connect` · `online.local.start` · `online.disconnect` 와 감시 값(`Online.SessionState` · `Online.SessionClientCount`)은 `OnlineSessionSubsystem` 의 `FUNCTION( DevCommand | Watch )` 다.
 *          여기 남은 status 는 getter 셋을 한 줄로 묶은 개발용 글이라 반사로 옮기지 않는다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct OnlineSessionSubsystemDevCommandsInternal
        {
            static DevCommandResult runStatus( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "online: no game instance" );
                StringBuilder<constant::buffer::kMax256> reply;
                reply.appendFormat( "online: %#, %# kit clients, local server %#", getEnumName( pSession->getState() ), pSession->getClientCount(), pSession->hasLocalServer() ? "on" : "off" );
                return DevCommandReply::ok( string( reply.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( OnlineStatus, "online.status", "online.status", "Show the online session state, its kit client count and whether an in-process server runs", &OnlineSessionSubsystemDevCommandsInternal::runStatus );
} // namespace sw
