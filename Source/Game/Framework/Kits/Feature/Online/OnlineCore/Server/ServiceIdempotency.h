/**
 * @file ServiceIdempotency.h
 * @brief 멱등 요청 기록입니다. (주인 계정, 범위, 멱등 키 128 비트)마다 처음 낸 응답 바이트를 둡니다. 효과와 같은 트랜잭션에 넣어, 응답을 잃고 다시 온 요청이 효과를 두 번 내지 않게 합니다.
 * @details - 기록은 `kAbsentVersion` 조건(SQL 에서는 기본 키 고유 제약)으로 넣는다. 같은 요청이 두 서버에서 동시에 커밋되어도 하나만 이긴다
 *            (다른 쪽은 `Conflict` → 기록을 읽어 그 응답을 돌려준다).
 *          - 키는 `<주인 계정 16진>/<범위>/<키 위><키 아래>` 다. 주인은 요청을 낸 계정이고 인자로 빼먹을 수 없어서, 탈퇴 정리(`deleteAccount`)가 계정 접두어 하나로 모두 지운다.
 *            범위는 키트가 정한 일의 이름(`chat.report`, 다른 표의 키)이고, 멱등 키는 클라이언트가 재시도마다 같은 값을 쓰는 값(상위 · 하위 64 비트)이다.
 *            전송 층의 멱등 기억은 메모리라 서버 재시작을 넘지 못한다. 이 기록이 그 공백을 메운다.
 *          - 값은 요청 지문 8 바이트, 쓴 시각 8 바이트, 응답 순이다. 지문은 부르는 쪽이 요청 칸을 `Hasher` 로 접은 값이다. 같은 키에 다른 내용이 오면 처음 응답을 돌려주지 않고
 *            `Invalid` 다(Stripe 는 매개변수가 다르면 거절한다). 지문이 없으면 키를 재사용한 다른 요청이 처음 요청의 성공을 받는다.
 *          - 만료는 TTL 색인 규칙(`makeTTLRule`, 색인 `<쓴 시각>/<기록 키>`)이 지운다. 기간은 원장 보존(`OnlineServerConfig::_ledgerRetention`)과 같은 칸이다.
 *            GM 지급 · 길드 허용은 기록이 지워진 뒤 온 재시도가 값을 한 번 더 옮기므로, 분개 키가 재시도를 가리는 기간보다 짧으면 안 된다. 기간 0 은 지우지 않음이다.
 *          Stripe 의 Idempotency-Key · AWS 의 ClientToken 과 같은 모양이다. Stripe 는 24 시간 뒤 지우지만 여기는 원장 기간에 맞췄다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Hash/ID128.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;
    class ServiceCommitAttempt;
    struct OnlineServerKitContext;
    struct OnlineServerKitEntry;

    /** @brief 멱등 기록 도우미입니다. 저장소 스레드(`ServiceStoreJob::run` 안)에서 씁니다. */
    REFLECT( DevReflect )
    struct SW_ONLINE_CORE_SERVER_API ServiceIdempotency
    {
        REFLECT_BODY( DevReflect );
        /** @brief 멱등 요청 하나를 가리키는 값입니다(주인 · 범위 · 키 · 지문). `findReply` 와 `commit` 이 같은 값을 받아 두 호출의 칸이 어긋날 수 없다. */
        struct IdempotentRequest
        {
            AccountID         _ownerID{ kInvalidAccountID }; ///< 요청을 낸 계정(탈퇴 정리의 접두어)
            string_view       _scope{};                      ///< 키트가 정한 일의 이름. 값은 요청을 처리하는 동안 살아 있어야 한다
            NetIdempotencyKey _key{};
            uint64            _requestHash{ 0 }; ///< 요청 칸을 `Hasher` 로 접은 지문
        };

        static constexpr int32 kCommitWriteCount = 2; ///< `commit` 이 트랜잭션에 더하는 쓰기(기록 · TTL 색인 줄). 쓰기 상한을 셈하는 쪽이 본다

        /** @brief 이미 처리한 요청이면 Ok 와 그때의 응답, 처음이면 NotFound, 같은 키로 지문이 다른 요청이면 Invalid 입니다. */
        [[nodiscard]] static ServiceStoreResult findReply( IServiceStoreConnection& connection, const IdempotentRequest& request, vector<uint8>& outReplyBytes );
        /**
         * @brief @p inoutTransaction 에 기록과 TTL 색인 줄을 넣어("없어야 한다" 조건) 커밋하고, 적용됐는지 모르는 실패(`Unavailable`)면 기록을 다시 읽어 가립니다(멱등 규칙 하나).
         * @param now 기록의 기준 시각. 만료는 이 시각부터 잰다
         * @return `Ok`(@p replyBytes 가 저장된 답이다), `Conflict`(시도 함수는 빈 값으로 다시 한다. 같은 키가 그사이 커밋됐으면 다음 시도의 `findReply` 가 찾는다), 그 밖은 저장소 결과입니다.
         */
        [[nodiscard]] static ServiceStoreResult commit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, const IdempotentRequest& request, UnixMilliseconds now,
                                                        vector<uint8> replyBytes );
        /** @brief 탈퇴한 계정 @p accountID 의 기록과 그 TTL 색인 줄을 모두 지웁니다. 기록을 쓰는 키트마다 탈퇴 훅에서 부른다(먼저 부른 쪽이 지웠으면 할 일이 없다). */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID );

        /**
         * @brief 기록의 TTL 규칙을 `IOnlineServerKit::addSharedTTLRule` 로 올립니다. 기록을 쓰는 키트가 `initialize` 에서 부르고, 먼저 선 키트의 것 하나만 남는다.
         * @details 기간은 원장 보존(`OnlineServerConfig::_ledgerRetention`)과 같은 칸이라 분개 키보다 먼저 지워지지 않는다.
         */
        [[nodiscard]] static expected<void> addTTLRule( OnlineServerKitContext& context, const OnlineServerKitEntry& entry );

    private:
        FUNCTION( TestCallable )
        static const ServiceOpaqueTable& getTable(); ///< "service_idempotency"
        FUNCTION( TestCallable )
        static const ServiceIndexTable& getExpiryTable(); ///< "service_idempotency_expiry" — TTL 색인 `<쓴 시각 16 진>/<기록 키>`
        /** @brief 기록의 TTL 규칙입니다(색인 `service_idempotency_expiry`). */
        FUNCTION( TestCallable )
        static ServiceTTLRule makeTTLRule( Duration expireAfter );
    };
} // namespace sw
