#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/IPlatformLoginClient.h"

#include "Core/Process/Process.h"

namespace sw
{
    bool SystemExternalBrowser::openURL( string_view url )
    {
        if ( Process::launchURL( url ) == false ) // http(s) 가 아닌 주소는 `launchURL` 입구가 거절한다
        {
            SW_LOG_ERROR_ID( "SystemExternalBrowser.FailedLaunchSystemBrowser", "Failed to launch the system browser" );
            return false;
        }
        return true;
    }
} // namespace sw
