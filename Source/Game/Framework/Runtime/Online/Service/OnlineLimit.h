/**
 * @file OnlineLimit.h
 * @brief 온라인 서비스 여러 곳이 함께 지키는 상한입니다. 저장소, 캐시, 프로토콜이 따로 적으면 한쪽만 바뀌므로 여기 하나만 둡니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 온라인 서비스(저장소, 캐시, 프로토콜, 서비스 로직)가 나눠 쓰는 상한입니다. */
    struct OnlineLimit
    {
        static constexpr int32 kMaxKeySize = 256; ///< 저장소, 캐시, 우편함 키 한 개의 최대 길이
        /**
         * @brief 저장소 레코드 · 캐시 값 하나가 형식으로 커질 수 있는 끝입니다. 레코드 코덱(`ServiceRecordUtil::encode`)이 비밀을 지우려고 미리 잡는 블록의 크기라 설정으로 바꾸지 못한다.
         * @details 운영하는 상한은 서버 설정 `_limit._maxRecordBytes`(`OnlineLimitSettings`)이고 이 안에서 고른다. 커밋이 그 값을 본다(`ServiceReadSetConnection::commit`).
         */
        static constexpr int32 kMaxRecordSize      = 4 * 1024 * 1024;
        static constexpr int32 kMaxUserContentSize = 256 * 1024; ///< 사용자 제작 콘텐츠 하나의 개수 칸 폭. 운영하는 상한은 `_limit._maxUserContentBytes` 다
        static constexpr int32 kMaxReceiptSize     = 64 * 1024;  ///< 영수증 한 장의 개수 칸 폭. 운영하는 상한은 `_limit._maxReceiptBytes` 다
        static constexpr int32 kMaxConflictRetry   = 8;          ///< 저장소 충돌(낙관적 잠금) 때 시도 함수를 부르는 횟수의 상한(`ServiceCommitRunner`)
        /**
         * @brief 저장소 목록 읽기 한 번의 레코드 수 상한입니다(`ServiceListQuery::isWellFormed`). 쪽이 크면 메모리를 `개수 x kMaxRecordSize` 까지 쓴다.
         * @details 넘는 읽기는 자르지 않고 `Invalid` 로 거절한다 — `ServiceRecordReader::readPage` 는 `읽은 수 == 청한 수` 로 다음 쪽을 판단한다.
         *          가장 큰 정상 쪽은 계정당 업적 1024(`LeaderboardLimit::kMaxAchievementCount`)이고 `readAll` 이 마지막 쪽에 하나 더 청한다. 쪽 크기를 정하는 서버 설정이 이 상한을 `Max` 로 쓴다.
         */
        static constexpr int32 kMaxListPage = 2048;

        // 문자열 상한 — 와이어의 길이 칸 폭이다. 조용히 자르지 않고 거절한다.
        static constexpr int32 kMaxDisplayNameSize = 32;   ///< 표시 이름(UTF-8 바이트)
        static constexpr int32 kMaxFreeTextSize    = 1024; ///< 자유 글(사유 · 메모)
    };
} // namespace sw
