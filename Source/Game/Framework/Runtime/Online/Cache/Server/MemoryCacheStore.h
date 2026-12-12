/**
 * @file MemoryCacheStore.h
 * @brief 메모리 휘발성 저장소입니다. 서버 한 대와 테스트에 씁니다.
 *        데이터(`MemoryCacheDatabase`: 받은 시계(`IClock`), 게으른 만료, 채널 받은편지함)와 프런트(`MemoryCacheStore`)가 나뉩니다.
 * @details - 프런트의 `submit` 은 즉시 실행해 답을 큐에 넣는다(메모리 서비스 저장소와 같은 계약이며 결정적이다). "서버 둘" 테스트는 프런트 둘이 데이터 하나를 쓴다.
 *          - 만료는 읽을 때 지운다(게으른 만료, Valkey 와 같은 관측 결과). `now >= 만료 시각` 이면 없는 것이다.
 *            다시 읽지 않는 키(주소 · 이름마다의 시도 창)도 사라지게, 키 수가 청소 문턱에 닿으면 만료된 키를 한꺼번에 지운다(Valkey 의 능동 만료 자리).
 *          - 발행은 그 채널을 구독한 앞마다 받은편지함에 넣고, 앞의 `pollMessages` 가 꺼낸다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Time/IClock.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"

namespace sw
{
    /**
     * @class MemoryCacheDatabase
     * @brief 키별 값과 만료, 정렬 집합, 채널 구독과 받은편지함입니다. 잠금 하나로 모든 호출을 직렬화합니다(프런트 여럿이 같이 쓴다).
     */
    class SW_GAME_API MemoryCacheDatabase
    {
    public:
        static constexpr size_t kMinSweepThreshold = 4096; ///< 만료 청소를 시작하는 가장 작은 키 수. 청소 뒤 문턱은 max(이 값, 남은 키 수 × 2) 라 상각 O(1) 이다(`TokenBucketMap` 과 같은 셈)

        /**
         * @param clock 만료를 계산하는 시계입니다(운영 `SystemMonotonicClock`, 가짜 시각으로 도는 서버 · 테스트는 `ManualClock`). 데이터보다 오래 살아야 합니다(참조만 든다).
         */
        explicit MemoryCacheDatabase( const IClock& clock );

        /** @brief 요청 하나를 실행해 답을 돌려줍니다(요청 id 는 프런트가 채운다). 보내기 전의 형식 검사는 프런트가 맡습니다. */
        CacheReply execute( const CacheRequest& request );

        /** @brief 앞 하나를 받은편지함 주인으로 등록하고 그 구독을 돌려줍니다. 구독이 사라지면 받은편지함과 그 채널 구독을 모두 지웁니다. 번호는 @p outInboxID 로 받습니다. */
        [[nodiscard]] Subscription registerInbox( uint64& outInboxID );
        void                       subscribe( uint64 inboxID, string_view channel );
        void                       unsubscribe( uint64 inboxID, string_view channel );
        /** @brief @p inboxID 에 온 메시지를 @p outListMessage 뒤에 붙이고 비웁니다. 붙인 수입니다. */
        int32 takeMessages( uint64 inboxID, vector<CacheMessage>& outListMessage );

        /** @brief 받은 시계의 지금 시각(밀리초)입니다. */
        MonotonicMilliseconds getNow() const { return _clock.nowMilliseconds(); }
        /** @brief 들고 있는 값 · 정렬 집합 키 수입니다(만료됐지만 아직 지우지 않은 키도 센다). */
        size_t getStoredKeyCount() const;
        /** @brief 값과 정렬 집합을 모두 지웁니다(구독은 남긴다). 테스트의 "캐시 서버가 재시작해 비었다" 에 씁니다. */
        void clearData();

    private:
        struct ValueEntry
        {
            SecretBytes           _bytes{};     ///< `CacheValue::_bytes` 와 같다 — 세션 자료가 실려 덮이거나 지워질 때 지운다
            MonotonicMilliseconds _expiresAt{}; ///< 기준점(0) = 만료 없음
        };

        struct ScoreSetEntry
        {
            map<string, int64>    _mapMemberToScore{};
            MonotonicMilliseconds _expiresAt{};
        };

        struct Inbox
        {
            vector<CacheMessage> _listMessage{};
            vector<string>       _listChannel{};
        };

        /** @brief 받은편지함 @p id 의 구독이 풀렸습니다. 받은편지함을 지웁니다(`_mutex`). */
        void releaseSubscription( uint64 id );
        /** @brief 만료됐으면 지우고, 살아 있는 값이면 그것입니다. */
        ValueEntry*    findValue( const string& key, MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        ScoreSetEntry* findScoreSet( const string& key, MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 만료된 값 · 정렬 집합을 모두 지우고 다음 청소 문턱을 정합니다. */
        void removeExpired( MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 정렬 집합을 점수 내림차순 · 같은 점수는 멤버 바이트 내림차순으로 펼칩니다. */
        static vector<CacheScoredMember> makeRanking( const ScoreSetEntry& entry );

        void executeValue( const CacheRequest& request, MonotonicMilliseconds now, CacheReply& outReply ) SW_REQUIRES_LOCK( _mutex );
        void executeScore( const CacheRequest& request, MonotonicMilliseconds now, CacheReply& outReply ) SW_REQUIRES_LOCK( _mutex );
        void executePublish( const CacheRequest& request, CacheReply& outReply ) SW_REQUIRES_LOCK( _mutex );

    private:
        const IClock&                                     _clock;
        mutable mutex                                     _mutex;
        unordered_map<string, ValueEntry> _mapValue       SW_GUARDED_BY( _mutex );
        unordered_map<string, ScoreSetEntry> _mapScoreSet SW_GUARDED_BY( _mutex );
        unordered_map<uint64, Inbox> _mapInbox            SW_GUARDED_BY( _mutex );
        IDAllocator<uint64> _inboxIDAllocator             SW_GUARDED_BY( _mutex );
        size_t _sweepThreshold                            SW_GUARDED_BY( _mutex ); ///< 값 · 정렬 집합 키 수가 이 수에 닿으면 만료된 키를 청소한다
        /** @brief 이 객체가 내준 구독입니다(믹스인 상속 대신 합성). 풀리면 `releaseSubscription` 이 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        SubscriptionList<> _subscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &MemoryCacheDatabase::releaseSubscription, this ) };
    };
} // namespace sw

namespace sw
{
    /**
     * @class MemoryCacheStore
     * @brief 메모리 데이터의 프런트입니다. `submit` 이 즉시 실행하고 답은 `pollReplies` 까지 쌓는다. 서비스 스레드 하나가 쓴다.
     */
    class SW_GAME_API MemoryCacheStore final : public ICacheStore
    {
    public:
        /** @brief @p pDatabase 는 빌려 쓴다(앞보다 오래 산다). */
        explicit MemoryCacheStore( MemoryCacheDatabase* pDatabase );
        ~MemoryCacheStore() override;

        uint64 submit( const CacheRequest& request ) override;
        int32  pollReplies( vector<CacheReply>& outListReply ) override;

        void  subscribe( string_view channel ) override;
        void  unsubscribe( string_view channel ) override;
        int32 pollMessages( vector<CacheMessage>& outListMessage ) override;

        int32 getPendingCount() const override { return static_cast<int32>( _replyBuffer.getCount() ); }
        void  shutdown() override;

    private:
        EventBuffer<CacheReply> _replyBuffer; ///< 끝난 요청의 응답 — `pollReplies` 가 가져간다
        MemoryCacheDatabase*    _pDatabase;
        uint64                  _inboxID;
        Subscription            _inboxSubscription; ///< 데이터의 받은편지함. `shutdown` 이나 소멸이 지운다
        IDAllocator<uint64>     _requestIDAllocator;
        uint8                   _bShutdown;
    };
} // namespace sw
