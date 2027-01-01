/**
 * @file LiveOpsKitConfig.h
 * @brief 라이브 운영 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Runtime/LiveOpsTypes.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 라이브 운영 키트의 서버 설정입니다. 파일 경로는 프로젝트 루트 기준이고, 기동 때 절대 경로로 풀며 못 풀면 기동 실패입니다. */
    REFLECT()
    struct LiveOpsKitConfig
    {
        REFLECT_BODY();
        /** @brief 실제 푸시 제공자 설정 JSON 입니다(항목 형식은 `PushProviderConfig::readEntry`). 비우면 실제 제공자가 없습니다. 개발 구성은 이 파일에 가짜 종류(`LiveOpsDevExtension`)를 적어 가짜 제공자를 고른다. */
        PROPERTY()
        string _pushProvidersFile{};
        /** @brief 제공자 `https://` 서버를 검증할 CA 번들 PEM 입니다. `_pushProvidersFile` 이 https 주소를 쓰면 필수입니다. */
        PROPERTY()
        string _pushTrustFile{};
        /** @brief 토픽 알림 표(`liveops_push`)의 TTL 입니다. 이벤트 창이 끝난 뒤 이 기간이 지나면 TTL 쓸기가 지웁니다. */
        PROPERTY( Required )
        ServiceTTLConfig _pushClaimTTL{};
        /** @brief 끝난 이벤트 정의(`liveops_event`)의 TTL 입니다. 이벤트가 끝난 뒤 이 기간이 지나면 TTL 쓸기가 지웁니다. */
        PROPERTY( Required )
        ServiceTTLConfig _endedEventTTL{};
        /** @brief 계정마다 등록할 수 있는 기기 수입니다. 넘으면 가장 오래된 기기를 밀어냅니다. */
        PROPERTY( Required, Min = 1, Max = PushLimit::kMaxDevicePerAccount )
        int32 _pushMaxDevicePerAccount{ 0 };
        /** @brief 일시 실패와 제공자 지연을 다시 시도하는 횟수입니다. */
        PROPERTY( Required, Min = 1, Max = 16 )
        int32 _pushMaxRetry{ 0 };
        /** @brief 계정마다 한꺼번에 보낼 수 있는 알림 수(도배 제한의 버킷 크기)입니다. 서버 전체 창 한도가 그 절반이라 2 이상이어야 한다(`getPushAccountLimit`). */
        PROPERTY( Required, Min = 2, Max = 1000 )
        int32 _pushAccountBurst{ 0 };
        /** @brief 첫 재시도까지의 대기입니다. 시도마다 두 배가 됩니다. */
        PROPERTY( Required, Min = 1, Max = 60000, Units = ms )
        Duration _pushFirstBackoff{};
        /** @brief 계정마다 알림 하나가 다시 차는 간격입니다. */
        PROPERTY( Required, Min = 1000, Units = ms )
        Duration _pushAccountRefillInterval{};
        /** @brief 이벤트 정의를 저장소에서 다시 읽는 주기입니다. 버스가 놓친 다른 서버의 변경을 메웁니다. */
        PROPERTY( Required, Min = 1000, Max = 3600000, Units = ms )
        Duration _eventReloadPeriod{};
        /** @brief 열린 지 이만큼 안에 처음 본 이벤트만 시작 푸시를 냅니다. 서버가 다시 떠서 옛 이벤트를 다시 알리지 않습니다. `_eventReloadPeriod` 보다 짧으면 버스가 놓친 이벤트의 푸시를 거를 수 있습니다. */
        PROPERTY( Required, Min = 1000, Max = 86400000, Units = ms )
        Duration _eventStartGrace{};

        /** @brief 계정 도배 제한의 서버 전체 창입니다. 버킷 (`_pushAccountBurst`, `_pushAccountRefillInterval`) 보다 느슨하지 않게 옮긴다(`SharedWindowLimit::fromBucket`). */
        SharedWindowLimit getPushAccountLimit() const { return SharedWindowLimit::fromBucket( _pushAccountBurst, _pushAccountRefillInterval ); }
    };
} // namespace sw
