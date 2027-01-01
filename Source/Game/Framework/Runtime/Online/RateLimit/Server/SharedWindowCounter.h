/**
 * @file SharedWindowCounter.h
 * @brief 서버 사이에 나누는 고정 창 카운터입니다. 휘발 저장소의 키를 INCR 하고(새 키면 창 길이를 TTL 로 건다) 상한과 견줍니다.
 * @details - 온라인 서버의 속도 제한은 모두 이 셈 하나로 한다. 서버마다 메모리에 세면 서버 수만큼 한도가 곱해지고, 다른 서버로 다시 접속하면 셈이 비워진다.
 *          - 창은 키를 처음 센 때 열리고, TTL 이 지나면 저장소가 키를 지워 1 부터 다시 센다. 넘은 요청도 세지만 창은 늘어나지 않는다.
 *          - 앞 창의 끝과 뒤 창의 처음이 붙으면 짧은 시간에 상한의 두 배까지 지나간다. 토큰 버킷 값은 `SharedWindowLimit::fromBucket` 으로 옮겨 그 두 배가 버킷의 버스트를 넘지 않게 한다.
 *          - 저장소가 세지 못하면(닿지 못함 · 거절 · 라우터 없음) 거절한다(`SharedWindowResult::Unavailable`, fail-closed). 받아 주는 갈래는 없다.
 *          - 서비스 스레드 하나에서 쓴다. 완료는 라우터의 `poll` 안에서(맡기지 못하면 `record` 안에서) 한 번 불리고, `shutdown` 뒤에는 불리지 않는다.
 *          Valkey 의 INCR + EXPIRE 고정 창이고 Envoy 전역 속도 제한(lyft/ratelimit)과 같은 셈이다. 토큰 버킷을 비교 후 쓰기로 나누지 않은 까닭은 RESP 의 비교 후 쓰기가
 *          WATCH 동안 그 연결의 뒤 명령을 모두 세우기 때문이다(`RESPCacheStore` 의 `_blockingRequestID`). 요청마다 쓰면 캐시 전체가 한 줄로 선다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 서버 전체 고정 창 한도 하나(창 하나에 받는 수 · 창 길이)입니다.
     * @details 설정이 창으로 준 한도는 `fromWindow`, 토큰 버킷(버스트 C, 보충 간격 R)으로 준 한도는 `fromBucket` 으로 짓는다.
     */
    struct SharedWindowLimit
    {
        int32    _limit{ 0 };
        Duration _window{};

        /** @brief 창으로 준 한도입니다. */
        static constexpr SharedWindowLimit fromWindow( int32 limit, Duration window ) { return SharedWindowLimit{ limit, window }; }
        /**
         * @brief 토큰 버킷 (@p burst, @p refillInterval) 을 그보다 느슨하지 않은 고정 창으로 옮깁니다. 상한 L = ⌊C/2⌋, 창 W = L·R 이라 길게 본 속도 1/R 은 같다.
         * @details 길이 T 구간에 닿는 창은 ⌊T/W⌋ + 2 개까지라 지나가는 수는 L·(⌊T/W⌋ + 2) 이하다. L·⌊T/W⌋ 는 T/R 이하인 정수라 ⌊T/R⌋ 이하이고 2L ≤ C 이므로
         *          버킷의 상한 C + ⌊T/R⌋ 을 넘지 않는다. C 가 2 보다 작으면 L 이 0 이라 `isValid` 가 거짓이다(설정 검사가 C ≥ 2 를 요구한다).
         */
        static constexpr SharedWindowLimit fromBucket( int32 burst, Duration refillInterval ) { return SharedWindowLimit{ burst / 2, refillInterval * ( burst / 2 ) }; }

        constexpr bool isValid() const { return _limit > 0 && _window > Duration::zero(); }
    };

    /** @brief 창 하나를 센 결과입니다. */
    ENUM()
    enum class SharedWindowResult : uint8
    {
        Allowed = 0, ///< 세었고 상한 안이다
        OverLimit,   ///< 세었고 상한을 넘었다. 창이 끝날 때까지(길어야 창 길이) 넘은 채다
        Unavailable, ///< 저장소가 세지 못했다(닿지 못함 · 거절 · 라우터를 받지 않은 카운터). 거절한다
    };

    /** @brief 셈 하나의 판정입니다. 허용이 아니면 모두 거절이고, 거절 사유의 공통 오류와 기다릴 시간을 함께 줍니다. */
    struct SharedWindowDecision
    {
        SharedWindowResult _result{ SharedWindowResult::Unavailable };
        Duration           _retryAfter{}; ///< `OverLimit` 이면 창 길이(기다릴 시간의 위 끝), 아니면 0

        bool isAllowed() const { return _result == SharedWindowResult::Allowed; }
        /** @brief 거절 사유의 공통 오류입니다. 넘었으면 `kRateLimited`, 세지 못했으면 `kUnavailable`, 허용이면 `kOk` 입니다. */
        uint16 getError() const
        {
            switch ( _result )
            {
                case SharedWindowResult::Allowed:
                    return OnlineError::kOk;
                case SharedWindowResult::OverLimit:
                    return OnlineError::kRateLimited;
                case SharedWindowResult::Unavailable:
                    return OnlineError::kUnavailable;
            }
            return OnlineError::kUnavailable;
        }
    };

    /**
     * @class SharedWindowCounter
     * @brief 휘발 저장소 키 하나를 창 하나로 세는 카운터입니다. 키 · 한도는 부를 때마다 받으므로 한 객체로 여러 한도를 셉니다.
     */
    class SharedWindowCounter
    {
    public:
        /** @brief @p router 는 빌려 쓴다. 라우터가 먼저 사라지면 그 전에 `shutdown` 을 부른다. */
        void initialize( CacheStoreRouter& router )
        {
            _pRouter    = &router;
            _replyOwner = router.createReplySubscription();
        }
        /** @brief 기다리던 답을 버립니다. 그 완료는 불리지 않습니다(셈은 저장소에 이미 올랐을 수 있다). */
        void shutdown()
        {
            _replyOwner.reset();
            _pRouter = nullptr;
        }

        /**
         * @brief 키 @p key 를 세고 판정을 @p complete( const SharedWindowDecision& ) 로 넘깁니다. 센 값이 상한보다 크면 `OverLimit` 입니다.
         * @details 창 길이는 키가 새로 생길 때만 TTL 로 걸린다. 0 이면 만료가 없어 창이 닫히지 않으므로 부르는 쪽의 설정 검사가 `isValid` 한 한도만 넘긴다.
         * @param amount 이번에 셀 수(1 이상)입니다. 비싼 일은 무게만큼 센다. 왕복은 몇을 세든 하나다.
         */
        template <typename TComplete>
        void record( string_view key, const SharedWindowLimit& limit, TComplete&& complete, int32 amount = 1 )
        {
            if ( _pRouter == nullptr )
            {
                complete( SharedWindowDecision{} );
                return;
            }
            _pRouter->submit( CacheRequest::makeIncrement( key, amount, limit._window ), _replyOwner, [limit, complete = std::forward<TComplete>( complete )]( const CacheReply& reply ) mutable
            {
                SharedWindowDecision windowReply;
                if ( reply._result == ServiceStoreResult::Ok )
                {
                    const bool bOver        = reply._integer > limit._limit;
                    windowReply._result     = bOver ? SharedWindowResult::OverLimit : SharedWindowResult::Allowed;
                    windowReply._retryAfter = bOver ? limit._window : Duration::zero();
                }
                complete( windowReply );
            } );
        }

        /** @brief 세어 달라고 맡기고 답을 기다리는 요청 수입니다. */
        int32 getPendingCount() const { return _pRouter != nullptr ? _pRouter->getPendingCount( _replyOwner ) : 0; }

    private:
        Subscription      _replyOwner{};       ///< 라우터 답의 주인 몫(`initialize` 가 열고 `shutdown` 이 놓는다)
        CacheStoreRouter* _pRouter{ nullptr }; ///< 서버 사이에 나누는 휘발 저장소(빌려 쓴다)
    };
} // namespace sw
