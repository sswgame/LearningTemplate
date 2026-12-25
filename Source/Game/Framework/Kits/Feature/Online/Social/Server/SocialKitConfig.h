/**
 * @file SocialKitConfig.h
 * @brief 친구 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Social/Server/GuildLogic.h"
#include "Game/Framework/Kits/Feature/Online/Social/Server/SocialCounts.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 친구 키트의 서버 설정입니다. */
    REFLECT()
    struct SocialKitConfig
    {
        REFLECT_BODY();
        /** @brief 레벨 2 부터의 누적 경험치입니다(레벨 순서). 늘어나야 하며 없으면 모든 길드가 레벨 1 입니다. */
        PROPERTY()
        vector<int64> _listGuildLevelExperience{};
        /** @brief 만료된 길드 초대의 TTL 입니다. 만료 뒤 이 기간이 지나면 TTL 쓸기가 지웁니다. */
        PROPERTY( Required )
        ServiceTTLConfig _expiredInviteTTL{};
        /** @brief 만료된 가입 신청의 TTL 입니다. 만료 뒤 이 기간이 지나면 TTL 쓸기가 지웁니다. */
        PROPERTY( Required )
        ServiceTTLConfig _expiredApplicationTTL{};
        /** @brief 한 계정의 관계 수 상한입니다(친구 · 받은 신청 · 보낸 신청 · 막음). */
        PROPERTY( Required )
        SocialLinkSettings _links{};
        /** @brief 길드의 정원 · 신청 수 · 허용 수와 초대 · 신청의 수명입니다. */
        PROPERTY( Required )
        GuildSettings _guild{};
    };
} // namespace sw
