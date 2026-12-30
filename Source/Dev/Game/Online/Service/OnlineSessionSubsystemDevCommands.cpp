/**
 * @file OnlineSessionSubsystemDevCommands.cpp
 * @brief 온라인 세션의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details `online.connect` · `online.local.start` · `online.disconnect` 와 감시 값(`Online.SessionState` · `Online.SessionClientCount`)은 `OnlineSessionSubsystem` 의 `FUNCTION( DevCommand | Watch )` 다.
 *          여기 남은 status 는 getter 셋을 한 줄로 묶은 개발용 글이라 반사로 옮기지 않는다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kOnlineSessionCommandField{};
        template <>
        constexpr PrivateField<&OnlineSessionSubsystem::_localServer> kOnlineSessionCommandField<struct LocalServer>{};
        template <>
        constexpr PrivateField<&OnlineSessionSubsystem::_client> kOnlineSessionCommandField<struct Client>{};
        template <>
        constexpr PrivateField<&OnlineSessionSubsystem::_listClient> kOnlineSessionCommandField<struct ListClient>{};

        DevCommandResult runOnlineSessionStatus( const vector<string>& /*listArgument*/ )
        {
            const OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
            if ( pSession == nullptr )
                return DevCommandFailure::make( "online: no game instance" );
            return DevCommandReply::okFormat( "online: %#, %# kit clients, local server %#", EnumNameCache::getEnumName( kOnlineSessionCommandField<Client>.read( *pSession ).getState() ), kOnlineSessionCommandField<ListClient>.read( *pSession ).size(), kOnlineSessionCommandField<LocalServer>.read( *pSession ) != nullptr ? "on" : "off" );
        }
    } // namespace

    SW_DEV_COMMAND( OnlineStatus, "online.status", "online.status", "Show the online session state, its kit client count and whether an in-process server runs", &runOnlineSessionStatus );
} // namespace sw
