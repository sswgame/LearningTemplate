/**
 * @file ServerDirectoryKitConfig.h
 * @brief 서버 디렉터리 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ChannelSettings.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerDirectoryTypes.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 서버 목록 · 공지를 읽는 주기와 하트비트 한도입니다. 코드 기본값이 없다. */
    REFLECT()
    struct SW_KIT_SERVER_API ServerDirectorySettings
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _reloadPeriod{}; ///< 점검과 공지를 다시 읽는 주기이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _registryRefreshPeriod{}; ///< 서버 목록을 다시 읽는 주기이다
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _stale{}; ///< 하트비트가 이보다 오래된 서버는 고르지 않는다
    };

    /** @brief 서버 디렉터리 키트의 서버 설정입니다. */
    REFLECT()
    struct ServerDirectoryKitConfig
    {
        REFLECT_BODY();
        /** @brief 배정과 목록을 받는 서버 종류입니다. */
        PROPERTY( DefaultName )
        vector<string> _listServerType{ "game" };
        /** @brief 끝난 공지 · 점검 창의 TTL 입니다. 끝난 뒤 이 기간이 지나면 TTL 쓸기가 지웁니다(끝이 없는 것은 남긴다). */
        PROPERTY( Required )
        ServiceTTLConfig _endedAnnouncementTTL{};
        /** @brief 서버 목록 · 공지를 읽는 주기와 하트비트 한도입니다. */
        PROPERTY( Required )
        ServerDirectorySettings _refresh{};
        /** @brief 게임 채널 묶음입니다. 채널 목록이 비면 채널 기능이 꺼집니다. */
        PROPERTY()
        ChannelSettings _channel{};
        /** @brief 배정 한 번이 예약할 수 있는 좌석 수입니다. 좌석 수는 클라이언트가 보내는 값이라, 이 게임의 파티 상한을 넘는 배정은 `kInvalidRequest` 입니다. */
        PROPERTY( Required, Min = 1, Max = ServerDirectoryLimit::kMaxSeatCount )
        int32 _maxAssignSeat{ 0 };
        /** @brief 계정 하나가 창(`_assignSpan`) 하나에 받을 수 있는 배정 수입니다. 배정마다 좌석을 예약하므로, 되풀이 배정으로 서버를 찬 것처럼 만들지 못하게 한다. 넘으면 `kRateLimited` 입니다. */
        PROPERTY( Required, Min = 1 )
        int32 _assignLimit{ 0 };
        PROPERTY( Required, Min = 1, Units = ms )
        Duration _assignSpan{};

        /** @brief 배정의 서버 전체 창입니다. */
        SharedWindowLimit getAssignLimit() const { return SharedWindowLimit::fromWindow( _assignLimit, _assignSpan ); }
    };
} // namespace sw
