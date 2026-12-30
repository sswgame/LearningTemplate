/**
 * @file ServerBrowserScreenDevCommands.cpp
 * @brief `ServerBrowserScreen` 의 개발 명령입니다. 고른 서버는 로그(`ServerBrowser.Picked`)로 남깁니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/UI/UISubsystem.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Client/ServerBrowserScreen.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryTypes.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ServerBrowserScreenDevCommandsInternal
        {
            static void logPicked( const ServerListEntry& server )
            {
                SW_LOG_INFO_ID( "ServerBrowser.Picked", "[ServerBrowser] 서버 %# 를 골랐다", server._serverID );
            }

            static DevCommandResult runOpen( const vector<string>& listArgument )
            {
                ServerList* const  pServers = GameInstanceSubsystem::findSubsystem<ServerList>();
                UISubsystem* const pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
                if ( pServers == nullptr || pUI == nullptr )
                    return DevCommandFailure::make( "serverdirectory.browser: no server list model in the game scope" );
                const expected<string, DevCommandFailure> documentPath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
                if ( documentPath.has_value() == false )
                    return DevCommandFailure::make( documentPath.error() );
                const UIScreenHandle screen =
                    ServerBrowserScreen::open( *pUI, *documentPath, *pServers, listArgument[1],
                                               SW_DELEGATE_FUNCTION( ServerBrowserScreen::ServerSelectedDelegate, &ServerBrowserScreenDevCommandsInternal::logPicked ) );
                if ( screen == kInvalidUIScreenHandle )
                    return DevCommandFailure::make( "serverdirectory.browser: the document did not open" );
                return DevCommandReply::ok( "serverdirectory.browser: opened" );
            }
        };
    } // namespace

    // 서버 목록 모델(`ServerList`)은 게임이 게임 범위에 건다 — 게임 모듈은 클라이언트 키트를 링크하지 않으므로 화면은 여기서 연다.
    SW_DEV_COMMAND( ServerDirectoryBrowser, "serverdirectory.browser", "serverdirectory.browser <ui document> <server type>", "Open the server browser screen on the game's server list model",
                    &ServerBrowserScreenDevCommandsInternal::runOpen );
} // namespace sw
