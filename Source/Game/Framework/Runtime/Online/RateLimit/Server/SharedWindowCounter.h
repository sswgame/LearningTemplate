/**
 * @file SharedWindowCounter.h
 * @brief 서버 사이에 나누는 고정 창 카운터입니다. 휘발 저장소의 키를 INCR 하고(새 키면 창 길이를 TTL 로 건다) 상한과 견줍니다.
 * @details - `TokenBucketMap` 은 서버마다 메모리에 세어 서버 수만큼 한도가 곱해진다. 계정 · 주소 하나의 한도를 서버 전체에서 한 번만 세야 하면 이 형식을 함께 쓴다.
 *          - 창은 키를 처음 센 때 열리고, TTL 이 지나면 저장소가 키를 지워 1 부터 다시 센다. 넘은 요청도 세지만 창은 늘어나지 않는다.
 *          - 앞 창의 끝과 뒤 창의 처음이 붙으면 짧은 시간에 상한의 두 배 가까이 지나간다. 몰아 보내기까지 막을 자리는 서버의 `TokenBucketMap` 을 앞에 둔다(`LoginLogic` · `PartyLobbyLogic`).
 *          - 저장소가 세지 못한 요청(`NotCounted`)을 받을지는 부르는 쪽이 정한다. 이 형식이 대신 통과시키지 않는다.
 *          - 서비스 스레드 하나에서 쓴다. 완료는 라우터의 `poll` 안에서(맡기지 못하면 `record` 안에서) 한 번 불리고, `shutdown` 뒤에는 불리지 않는다.
 *          Valkey 의 INCR + EXPIRE 고정 창과 같은 셈이다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"

#include "Game/Framework/Runtime/Online/Cache/Server/CacheStoreRouter.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"

namespace sw
{
    /** @brief 창 하나를 센 결과입니다. */
    enum class SharedWindowResult : uint8
    {
        Allowed = 0, ///< 세었고 상한 안이다
        OverLimit,   ///< 세었고 상한을 넘었다. 창이 끝날 때까지(길어야 창 길이) 넘은 채다
        NotCounted   ///< 저장소가 세지 못했다(닿지 못함 · 거절 · 라우터를 받지 않은 카운터). 받을지는 부르는 쪽이 정한다
    };
} // namespace sw

namespace sw
{
    /**
     * @class SharedWindowCounter
     * @brief 휘발 저장소 키 하나를 창 하나로 세는 카운터입니다. 키 · 상한 · 창 길이는 부를 때마다 받으므로 한 객체로 여러 한도를 셉니다.
     */
    class SharedWindowCounter
    {
    public:
        /** @brief @p router 는 빌려 쓴다. 라우터가 먼저 사라지면 그 전에 `shutdown` 을 부른다. */
        void initialize( CacheStoreRouter& router )
        {
            _pRouter    = &router;
            _replyOwner = router.openReplyOwner();
        }
        /** @brief 기다리던 답을 버립니다. 그 완료는 불리지 않습니다(셈은 저장소에 이미 올랐을 수 있다). */
        void shutdown()
        {
            _replyOwner.reset();
            _pRouter = nullptr;
        }

        /**
         * @brief 키 @p key 를 하나 세고 결과를 @p complete( SharedWindowResult ) 로 넘깁니다. 센 값이 @p limit 보다 크면 `OverLimit` 입니다.
         * @details @p window 는 키가 새로 생길 때만 TTL 로 걸린다. 0 이면 만료가 없어 창이 닫히지 않으므로 부르는 쪽의 설정 검사가 0 보다 큰 값만 넘긴다.
         */
        template <typename TComplete>
        void record( string_view key, int32 limit, Duration window, TComplete&& complete )
        {
            if ( _pRouter == nullptr )
            {
                complete( SharedWindowResult::NotCounted );
                return;
            }
            _pRouter->submit( CacheRequest::makeIncrement( key, 1, window ), _replyOwner, [limit, complete = std::forward<TComplete>( complete )]( const CacheReply& reply ) mutable
            {
                if ( reply._result != ServiceStoreResult::Ok )
                    complete( SharedWindowResult::NotCounted );
                else
                    complete( reply._integer > limit ? SharedWindowResult::OverLimit : SharedWindowResult::Allowed );
            } );
        }

        /** @brief 세어 달라고 맡기고 답을 기다리는 요청 수입니다. */
        int32 getPendingCount() const { return _pRouter != nullptr ? _pRouter->getPendingCount( _replyOwner ) : 0; }

    private:
        Subscription      _replyOwner{};       ///< 라우터 답의 주인 몫(`initialize` 가 열고 `shutdown` 이 놓는다)
        CacheStoreRouter* _pRouter{ nullptr }; ///< 서버 사이에 나누는 휘발 저장소(빌려 쓴다)
    };
} // namespace sw
