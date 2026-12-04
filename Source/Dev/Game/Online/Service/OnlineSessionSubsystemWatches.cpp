/**
 * @file OnlineSessionSubsystemWatches.cpp
 * @brief 온라인 세션의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/WallClock.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"

#include "Game/Framework/Runtime/Foundation/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Service/IOnlineLocalServer.h"
#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Network/Transport/IStreamTransport.h"
#include "Foundation/Network/Transport/PlatformSocketUtil.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct OnlineSessionSubsystemWatchesInternal
        {
            // 개발 명령 - 게임 코드 없이 세션을 시나리오와 스크립트가 움직인다.
            [[nodiscard]] static bool tryGetState( const GameObjectManager* pManager, AutomationWatchValue& outValue )
            {
                (void)pManager;
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue.setEnum( pSession->getState() );
                return true;
            }

            [[nodiscard]] static bool tryGetClientCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->getClientCount() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( onlineSessionState, "Online.SessionState", "OnlineClientState name of the online session", &OnlineSessionSubsystemWatchesInternal::tryGetState, Simulation );
    SW_AUTOMATION_WATCH( onlineSessionClientCount, "Online.SessionClientCount", "Kit clients the online session built from the loaded kits", &OnlineSessionSubsystemWatchesInternal::tryGetClientCount, Simulation );
} // namespace sw
