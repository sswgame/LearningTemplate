/**
 * @file ServerDirectoryKitConfig.h
 * @brief 서버 디렉터리 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ChannelPolicy.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 서버 목록 · 공지를 읽는 주기와 하트비트 한도입니다. 코드 기본값이 없다. */
    REFLECT()
    struct SW_KIT_SERVER_API ServerDirectoryPolicy
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _reloadPeriod{}; ///< 점검과 공지를 다시 읽는 주기이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _registryRefreshPeriod{}; ///< 서버 목록을 다시 읽는 주기이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _stale{}; ///< 하트비트가 이보다 오래된 서버는 고르지 않는다
    };
} // namespace sw

namespace sw
{
    /** @brief 서버 디렉터리 키트의 서버 설정입니다. */
    REFLECT()
    struct ServerDirectoryKitConfig
    {
        REFLECT_BODY();
        /** @brief 배정과 목록을 받는 서버 종류입니다. */
        PROPERTY( DefaultName )
        vector<string> _listServerKind{ "game" };
        /** @brief 끝난 공지 · 점검 창의 TTL 입니다. 끝난 뒤 이 기간이 지나면 TTL 쓸기가 지웁니다(끝이 없는 것은 남긴다). */
        PROPERTY( Required )
        ServiceTTLConfig _endedAnnouncementTTL{};
        /** @brief 서버 목록 · 공지를 읽는 주기와 하트비트 한도입니다. */
        PROPERTY( Required )
        ServerDirectoryPolicy _refresh{};
        /** @brief 게임 채널 묶음입니다. 채널 목록이 비면 채널 기능이 꺼집니다. */
        PROPERTY()
        ChannelPolicy _channel{};
    };
} // namespace sw
