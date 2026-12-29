/**
 * @file MemoryCacheStore.h
 * @brief 메모리 휘발성 저장소입니다. 서버 한 대와 테스트에 씁니다.
 *        데이터(`MemoryCacheDatabase`: 받은 시계(`ClockReference`), 게으른 만료, 채널 구독자)와 프런트(`MemoryCacheStore`)가 나뉩니다.
 * @details - 프런트의 `submit` 은 즉시 실행해 답을 큐에 넣는다(메모리 서비스 저장소와 같은 계약이며 결정적이다). "서버 둘" 테스트는 프런트 둘이 데이터 하나를 쓴다.
 *          - 만료는 읽을 때 지운다(게으른 만료, Valkey 와 같은 관측 결과). `now >= 만료 시각` 이면 없는 것이다.
 *            다시 읽지 않는 키(주소 · 이름마다의 시도 창)도 사라지게, 키 수가 청소 문턱에 닿으면 만료된 키를 한꺼번에 지운다(Valkey 의 능동 만료 자리).
 *          - 발행은 그 채널을 구독한 앞마다 제 큐에 넣고, 앞의 `pollMessages` 가 꺼낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Event/MessageBroker.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Cache/Server/ICacheStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MemoryCacheDatabase
     * @brief 키별 값과 만료, 정렬 집합, 채널 구독자와 그 메시지 큐입니다. 프런트 여럿이 같이 쓴다.
     * @details 값 · 정렬 집합은 데이터 잠금(`_mutex`) 하나로, 채널 구독자 · 메시지 큐는 브로커(`_messageBroker`)의 잎 잠금으로 직렬화한다.
     *          발행은 데이터 잠금을 쥔 채 브로커 잠금을 잡는다(이 순서 하나뿐이다).
     */
    REFLECT( DevReflect )
    class SW_GAME_API MemoryCacheDatabase
    {
    public:
        REFLECT_BODY( DevReflect );

        static constexpr size_t kMinSweepThreshold = 4096; ///< 만료 청소를 시작하는 가장 작은 키 수. 청소 뒤 문턱은 max(이 값, 남은 키 수 × 2) 라 상각 O(1) 이다

        /** @brief 키 하나의 값입니다. 값 구조체뿐이라 공개하고, 테스트가 반사 개발 칸 `_mapValue` 의 원소 형식을 이름으로 쓴다. */
        struct ValueEntry
        {
            SecretBytes           _bytes{};     ///< `CacheValue::_bytes` 와 같다 — 세션 자료가 실려 덮이거나 지워질 때 지운다
            MonotonicMilliseconds _expiresAt{}; ///< 기준점(0) = 만료 없음
        };

        /** @brief 정렬 집합 하나입니다. `ValueEntry` 와 같은 까닭으로 공개한다(`_mapScoreSet` 의 원소 형식). */
        struct ScoreSetEntry
        {
            map<string, int64>    _mapMemberToScore{};
            MonotonicMilliseconds _expiresAt{};
        };

        /**
         * @param clock 만료를 계산하는 시계입니다. 서버 조립(`OnlineServerRuntime`)은 서비스 시각을 따르는 시계를 주고, 캐시만 보는 테스트는 `ManualClock` 을 줍니다. 데이터보다 오래 살아야 합니다(참조만 든다).
         *              이 데이터를 쓰는 서비스의 시각과 다른 박자로 흐르는 시계를 주면, 기록을 다시 쓰는 주기(서비스 시각)보다 시한(이 시계)이 먼저 끝난다.
         */
        explicit MemoryCacheDatabase( ClockReference clock );

        /** @brief 요청 하나를 실행해 답을 돌려줍니다(요청 id 는 프런트가 채운다). 보내기 전의 형식 검사는 프런트가 맡습니다. */
        CacheReply execute( const CacheRequest& request );

        /** @brief 앞 하나를 구독자로 등록하고 그 구독을 돌려줍니다. 구독이 사라지면 구독자와 그 채널 구독을 모두 지웁니다. 번호는 @p outSubscriberID 로 받습니다. */
        [[nodiscard]] Subscription registerSubscriber( uint64& outSubscriberID ) { return _messageBroker.registerSubscriber( outSubscriberID ); }
        void                       subscribe( uint64 subscriberID, string_view channel ) { _messageBroker.subscribe( subscriberID, channel ); }
        void                       unsubscribe( uint64 subscriberID, string_view channel ) { _messageBroker.unsubscribe( subscriberID, channel ); }
        /** @brief @p subscriberID 에 온 메시지를 @p outListMessage 뒤에 붙이고 비웁니다. 붙인 수입니다. */
        int32 takeMessages( uint64 subscriberID, vector<CacheMessage>& outListMessage ) { return _messageBroker.takeMessages( subscriberID, outListMessage ); }

    private:
        /** @brief 만료됐으면 지우고, 살아 있는 값이면 그것입니다. */
        ValueEntry*    findValue( const string& key, MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        ScoreSetEntry* findScoreSet( const string& key, MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 만료된 값 · 정렬 집합을 모두 지우고 다음 청소 문턱을 정합니다. */
        void removeExpired( MonotonicMilliseconds now ) SW_REQUIRES_LOCK( _mutex );
        void executeValue( const CacheRequest& request, MonotonicMilliseconds now, CacheReply& outReply ) SW_REQUIRES_LOCK( _mutex );
        void executeScore( const CacheRequest& request, MonotonicMilliseconds now, CacheReply& outReply ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 발행은 시각을 쓰지 않습니다. 세 갈래가 같은 꼴이어야 `execute` 가 연산 목록의 키 종류 칸으로 부릅니다. */
        void executePublish( const CacheRequest& request, MonotonicMilliseconds now, CacheReply& outReply ) SW_REQUIRES_LOCK( _mutex );

    private:
        const ClockReference _clock;
        PROPERTY( NoSave ) ///< 테스트가 잠금을 쥐고 키 수를 읽는다(개발 구성 칸)
        mutable mutex _mutex;
        PROPERTY( NoSave )
        unordered_map<string, ValueEntry> _mapValue SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        unordered_map<string, ScoreSetEntry> _mapScoreSet SW_GUARDED_BY( _mutex );
        size_t _sweepThreshold                            SW_GUARDED_BY( _mutex ); ///< 값 · 정렬 집합 키 수가 이 수에 닿으면 만료된 키를 청소한다
        MessageBroker<CacheMessage>                       _messageBroker;          ///< 채널 구독자와 그 메시지 큐. 제 잎 잠금을 든다(맨 끝 멤버라 구독을 먼저 무효화한다)
    };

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
        uint64                  _subscriberID;
        Subscription            _subscriberRegistration; ///< 데이터에 등록한 구독자. `shutdown` 이나 소멸이 지운다
        IDAllocator<uint64>     _requestIDAllocator;
        uint8                   _bShutdown;
    };
} // namespace sw
