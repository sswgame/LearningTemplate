/**
 * @file ChatKitConfig.h
 * @brief 채팅 키트의 서버 설정입니다(`_mapKit` 의 키트 설정 객체).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Server/ChatWordFilter.h"
#include "Game/Framework/Runtime/Online/Report/ServiceReport.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 채팅 키트의 서버 설정입니다. 경로는 프로젝트 루트 기준입니다. 데이터 파일 경로는 코드 기본값 없이 설정에 적습니다. */
    REFLECT()
    struct ChatKitConfig
    {
        REFLECT_BODY();
        /** @brief 금칙어 파일입니다. 빈 글을 적으면 거르지 않습니다. */
        PROPERTY( Required )
        string _bannedWordsFile{};
        /** @brief 정규화가 건너뛸 글자 파일입니다(`ChatTextNormalizer`). */
        PROPERTY( Required )
        string _ignoredCharactersFile{};
        /** @brief 채팅 기록(귓속말 · 길드 · 파티 포함)의 TTL 입니다. TTL 쓸기가 보낸 뒤 이 기간이 지난 기록을 지웁니다(개인정보 보존 기간). */
        PROPERTY( Required )
        ServiceTTLConfig _historyTTL{};
        /** @brief 도배 방지(말하기 속도 · 같은 글 반복)의 한도입니다. 코드 기본값이 없다. */
        PROPERTY( Required )
        ChatSpamConfig _spam{};
        /** @brief 한 계정이 들어가 있을 수 있는 채널 수입니다. */
        PROPERTY( Required, Min = 1, Max = 1024 )
        int32 _maxChannelPerMember{ 0 };
        /** @brief 신고 스냅숏에 담는 메시지 수(신고한 메시지와 그 앞)입니다. 신고 레코드의 줄 상한(`ServiceReportConstant::kMaxLineCount`) 이하입니다. */
        PROPERTY( Required, Min = 1, Max = ServiceReportConstant::kMaxLineCount )
        int32 _reportContextCount{ 0 };
        /** @brief 계정마다 한꺼번에 낼 수 있는 신고 수(버킷 크기)입니다. 서버 전체 창 한도가 그 절반이라 2 이상이어야 한다(`getReportLimit`). */
        PROPERTY( Required, Min = 2, Max = 1000 )
        int32 _reportBurst{ 0 };
        /** @brief 계정마다 신고 하나가 다시 차는 간격입니다. */
        PROPERTY( Required, Min = 1000, Units = ms )
        Duration _reportRefillIntervalMs{};
        /** @brief 계정의 제재 조회를 기억하는 시간입니다. 이 시간 안에는 저장소를 다시 읽지 않습니다. */
        PROPERTY( Required, Min = 1000, Units = ms )
        Duration _sanctionCacheMs{};
        /** @brief 저장소가 늦을 때 쌓아 둘 채팅 기록 수입니다. 넘으면 오래된 것부터 버립니다. */
        PROPERTY( Required, Min = 1, Max = 1000000 )
        int32 _maxQueuedHistory{ 0 };
        /** @brief 제재 첫 읽기를 기다리는 말하기 요청의 상한(접속마다)입니다. */
        PROPERTY( Required, Min = 1, Max = 1024 )
        int32 _maxPendingSendPerMember{ 0 };
        /** @brief 그 대기열이 찼을 때 클라이언트에 알려 줄 기다릴 시간입니다. */
        PROPERTY( Required, Min = 1, Max = 600000, Units = ms )
        Duration _pendingSendRetryAfterMs{};

        /** @brief 신고의 서버 전체 창입니다. 버킷 (`_reportBurst`, `_reportRefillIntervalMs`) 보다 느슨하지 않게 옮긴다(`SharedWindowLimit::fromBucket`). */
        SharedWindowLimit getReportLimit() const { return SharedWindowLimit::fromBucket( _reportBurst, _reportRefillIntervalMs ); }
    };
} // namespace sw
