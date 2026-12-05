/**
 * @file ServiceIdempotency.h
 * @brief 멱등 요청 기록입니다. (범위, 멱등 키 128 비트)마다 처음 낸 응답 바이트를 둡니다. 효과와 같은 트랜잭션에 넣어, 응답을 잃고 다시 온 요청이 효과를 두 번 내지 않게 합니다.
 * @details - 기록은 `kAbsentVersion` 조건(SQL 에서는 기본 키 고유 제약)으로 넣는다. 같은 요청이 두 서버에서 동시에 커밋되어도 하나만 이긴다
 *            (다른 쪽은 `Conflict` → 기록을 읽어 그 응답을 돌려준다).
 *          - 범위는 요청을 낸 주체(계정 id 16 진수)다. 키는 클라이언트가 재시도마다 같은 값을 쓰는 멱등 키(상위 · 하위 64 비트)다.
 *            전송 층의 멱등 기억은 메모리라 서버 재시작을 넘지 못한다. 이 기록이 그 공백을 메운다.
 *          - 오래된 기록 지우기는 구현이 맡는다(SQL 구현은 만료 표시와 정리 작업). 메모리 구현은 지우지 않는다.
 *          - 기록은 요청 지문(부르는 쪽이 요청 칸을 `Hasher` 로 접은 값)을 응답 앞에 둔다. 같은 키에 다른 내용이 오면 처음 응답을 돌려주지 않고 `Invalid` 다
 *            (Stripe 는 매개변수가 다르면 거절한다). 지문이 없으면 키를 재사용한 다른 요청이 처음 요청의 성공을 받는다.
 *          Stripe 의 Idempotency-Key · AWS 의 ClientToken 과 같은 모양이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    class ServiceCommitAttempt;

    /** @brief 멱등 기록 도우미입니다. 저장소 스레드(`ServiceStoreJob::run` 안)에서 씁니다. */
    struct SW_ONLINE_CORE_SERVER_API ServiceIdempotency
    {
        static const ServiceOpaqueTable& getTable();
        /** @brief 이미 처리한 요청이면 Ok 와 그때의 응답, 처음이면 NotFound, 같은 키로 지문이 다른 요청이면 Invalid 입니다. */
        [[nodiscard]] static ServiceStoreResult findReply( IServiceStoreConnection& connection, string_view scope, uint64 keyHigh, uint64 keyLow, uint64 requestHash,
                                                           vector<uint8>& outReplyBytes );
        /**
         * @brief @p inoutTransaction 에 기록을 넣어("없어야 한다" 조건) 커밋하고, 적용됐는지 모르는 실패(`Unavailable`)면 기록을 다시 읽어 가립니다(멱등 규칙 하나).
         * @return `Ok`(이번이든 앞이든 적용됐다), `Conflict`(시도 함수는 빈 값으로 다시 한다. 같은 키가 그사이 커밋됐으면 다음 시도의 `findReply` 가 찾는다), 그 밖은 저장소 결과입니다.
         */
        [[nodiscard]] static ServiceStoreResult commit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, string_view scope, uint64 keyHigh, uint64 keyLow,
                                                        uint64 requestHash, vector<uint8> replyBytes );
    };
} // namespace sw
