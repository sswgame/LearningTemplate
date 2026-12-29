/**
 * @file FriendListScreenDevCommands.cpp
 * @brief `FriendListScreen` 의 개발 명령입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/ListViewWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Game/Framework/Kits/Feature/Online/Social/Client/FriendListScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct FriendListScreenDevCommandsInternal
        {
            static DevCommandResult runOpen( const vector<string>& listArgument )
            {
                FriendList* const  pFriends = GameInstanceSubsystem::findSubsystem<FriendList>();
                UISubsystem* const pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
                if ( pFriends == nullptr || pUI == nullptr )
                    return DevCommandFailure::make( "social.friendlist: no friend list model in the game scope" );
                const expected<string, DevCommandFailure> documentPath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
                if ( documentPath.has_value() == false )
                    return DevCommandFailure::make( documentPath.error() );
                if ( ( FriendListScreen::open( *pUI, *documentPath, *pFriends ) != kInvalidUIScreenHandle ) == false )
                    return DevCommandFailure::make( "social.friendlist: the document did not open" );
                return DevCommandReply::ok( "social.friendlist: opened" );
            }
        };
    } // namespace

    // 게임은 친구 목록 모델(`FriendList`)을 게임 범위에 건다 — 게임 모듈은 클라이언트 키트를 링크하지 않으므로 화면은 키트가 연다.
    SW_DEV_COMMAND( SocialFriendList, "social.friendlist", "social.friendlist <ui document>", "Open the friend list screen on the game's friend list model", &FriendListScreenDevCommandsInternal::runOpen );
} // namespace sw
