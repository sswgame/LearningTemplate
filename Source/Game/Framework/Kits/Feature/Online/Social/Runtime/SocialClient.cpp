#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/SocialClient.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Localization/LocalizationSubsystem.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    // Social 키트의 글(엔진 현지화 폴더의 `kits/social/`) — 이 모듈이 올라온 동안 조회 사슬에 든다(언리얼 플러그인 현지화 타깃)
    SW_LOCALIZATION_PROJECT( SocialKit, "engine/localization/kits/social/social.locproject.xml" );
} // namespace sw

namespace sw
{
    SocialClient::SocialClient()
        : _notificationConsumerLock{}
        , _notificationBuffer{}
    {
    }

    void SocialClient::onPush( SocialMethod::Notification, const SocialNotification& body )
    {
        SocialNotification notification = body;
        _notificationBuffer.push( std::move( notification ) );
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( SocialClient );
} // namespace sw
