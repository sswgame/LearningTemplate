/**
 * @file MessageBroker.h
 * @brief 주제를 구독한 쪽마다 제 큐에 메시지를 넣어 주는 프로세스 안 발행 · 구독 중개자입니다. 서버 버스 브로커(`LocalServerBusBroker`)와 메모리 캐시의 발행(`MemoryCacheDatabase`)이 함께 쓴다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Event/EventBuffer.h"

namespace sw
{
    /**
     * @class MessageBroker
     * @brief 구독자마다 메시지 큐와 구독 주제 목록을 두고, 주제로 보낸 메시지를 그 주제를 구독한 쪽마다 넣습니다.
     * @details 잠금 하나로 모든 호출을 직렬화한다(받는 쪽들이 다른 스레드여도 된다). 이 잠금은 잎 잠금이다: 쥔 채 바깥을 부르지 않고,
     *          `deliver` 의 @p makeMessage 는 메시지를 만들기만 한다. 그래서 주인이 제 잠금을 쥔 채 `deliver` 를 불러도(메모리 캐시: 데이터 잠금 → 브로커 잠금)
     *          거꾸로 잡는 길이 없다. Valkey pub/sub 의 채널 구독과 같은 모양이다. 해제 델리게이트가 주소를 들어 복사 · 이동하지 않고, 받는 쪽보다 오래 산다.
     *          구독자의 큐는 `NotificationBuffer` 라 꺼내지 않는 받는 쪽의 메시지는 상한에서 오래된 절반을 버린다(pub/sub 은 느린 구독자를 기다리지 않는다 —
     *          Valkey `client-output-buffer-limit pubsub` 은 끊고, 여기는 최근 것을 남긴다). 버린 수는 개발 구성의 `_droppedMessageCount` 가 센다.
     * @tparam TMessage 구독자의 큐에 쌓는 메시지. 이동만 되는 형식도 된다
     */
    template <typename TMessage>
    class MessageBroker
    {
    public:
        MessageBroker()
            : _mutex{}
            , _mapSubscriber{}
            , _mapTopicSubscriber{}
            , _subscriberIDAllocator{}
            , _droppedMessageCount{}
        {
        }

        MessageBroker( const MessageBroker& )            = delete;
        MessageBroker& operator=( const MessageBroker& ) = delete;

        /** @brief 구독자를 등록하고 그 등록을 쥐는 구독을 돌려줍니다. 구독이 사라지면 구독자와 그 주제 구독을 지웁니다. 번호는 @p outSubscriberID 로 받아 아래 함수에 넘깁니다. */
        [[nodiscard]] Subscription registerSubscriber( uint64& outSubscriberID )
        {
            {
                scoped_lock<mutex> lock{ _mutex };
                outSubscriberID                 = _subscriberIDAllocator.allocate();
                _mapSubscriber[outSubscriberID] = Subscriber{};
            }
            return _subscriptionTarget.makeSubscription( outSubscriberID );
        }

        void subscribe( uint64 subscriberID, string_view topic )
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         subscriberIt = _mapSubscriber.find( subscriberID );
            if ( subscriberIt == _mapSubscriber.end() )
                return;
            if ( VectorUtil::addUnique( subscriberIt->second._listTopic, topic ) )
                _mapTopicSubscriber[string{ topic }].push_back( subscriberID );
        }

        void unsubscribe( uint64 subscriberID, string_view topic )
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         subscriberIt = _mapSubscriber.find( subscriberID );
            if ( subscriberIt == _mapSubscriber.end() )
                return;
            const size_t removedCount = VectorUtil::removeIf( subscriberIt->second._listTopic, [&topic]( const string& subscribed )
            { return subscribed == topic; } );
            if ( removedCount != 0 )
                removeFromTopic( topic, subscriberID );
        }

        /**
         * @brief @p topic 을 구독한 쪽마다 `makeMessage()` 가 만든 메시지를 넣습니다. 받은 수입니다.
         * @details 메시지는 구독자마다 새로 만든다(받는 쪽마다 제 사본을 꺼낸다). @p makeMessage 는 잠금 안에서 불리므로 메시지만 만든다.
         *          주제 → 구독자 색인으로 찾아, 그 주제를 구독하지 않은 구독자는 보지 않는다. 넣는 차례는 구독한 차례다.
         */
        template <typename TMakeMessage>
        int32 deliver( string_view topic, const TMakeMessage& makeMessage )
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         topicIt = ContainerUtil::find( _mapTopicSubscriber, topic );
            if ( topicIt == _mapTopicSubscriber.end() )
                return 0;
            int32 receiverCount = 0;
            for ( const uint64 subscriberID : topicIt->second )
            {
                const auto subscriberIt = _mapSubscriber.find( subscriberID );
                if ( subscriberIt == _mapSubscriber.end() )
                    continue;
                NotificationBuffer<TMessage>& buffer      = subscriberIt->second._messageBuffer;
                const size_t                  countBefore = buffer.getCount();
                buffer.push( makeMessage() );
                if ( buffer.getCount() <= countBefore ) // 상한에 닿아 오래된 것을 버렸다
                    _droppedMessageCount.add( countBefore + 1 - buffer.getCount() );
                ++receiverCount;
            }
            return receiverCount;
        }

        /** @brief 구독자 @p subscriberID 에 온 메시지를 @p outListMessage 뒤에 붙이고 비웁니다. 붙인 수입니다(없는 구독자이면 0). */
        int32 takeMessages( uint64 subscriberID, vector<TMessage>& outListMessage )
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         subscriberIt = _mapSubscriber.find( subscriberID );
            if ( subscriberIt == _mapSubscriber.end() )
                return 0;
            return static_cast<int32>( subscriberIt->second._messageBuffer.takeAll( outListMessage ) );
        }

    private:
        friend struct MessageBrokerTestAccess; ///< 테스트만 버린 수를 본다. 배포 공개 API 에 진단 조회를 두지 않는다

        struct Subscriber
        {
            NotificationBuffer<TMessage> _messageBuffer{};
            vector<string>               _listTopic{}; ///< 이 구독자가 구독한 주제. `_mapTopicSubscriber` 의 짝이고 구독자를 지울 때 색인에서 뺄 주제다
        };

        /** @brief 주제 @p topic 의 색인에서 구독자 @p subscriberID 를 뺍니다. 구독자가 없어진 주제는 지웁니다. */
        void removeFromTopic( string_view topic, uint64 subscriberID ) SW_REQUIRES_LOCK( _mutex )
        {
            const auto topicIt = ContainerUtil::find( _mapTopicSubscriber, topic );
            if ( topicIt == _mapTopicSubscriber.end() )
                return;
            VectorUtil::removeSingle( topicIt->second, subscriberID ); // 남은 구독자의 차례를 지킨다
            if ( topicIt->second.empty() )
                _mapTopicSubscriber.erase( topicIt );
        }

        /** @brief 구독자 @p id 의 구독이 풀렸습니다. 구독자와 그 주제 색인을 지웁니다. */
        void releaseSubscription( uint64 id )
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         subscriberIt = _mapSubscriber.find( id );
            if ( subscriberIt == _mapSubscriber.end() )
                return;
            for ( const string& topic : subscriberIt->second._listTopic )
            {
                removeFromTopic( topic, id );
            }
            _mapSubscriber.erase( subscriberIt );
        }

    private:
        mutable mutex                                             _mutex;
        unordered_map<uint64, Subscriber> _mapSubscriber          SW_GUARDED_BY( _mutex );
        unordered_map<string, vector<uint64>> _mapTopicSubscriber SW_GUARDED_BY( _mutex ); ///< 주제 → 구독한 쪽(구독한 차례). 전달이 구독자 전부를 훑지 않는다
        IDAllocator<uint64> _subscriberIDAllocator                SW_GUARDED_BY( _mutex );
        DevCounter                                                _droppedMessageCount; ///< 상한에서 버린 메시지 수(개발 구성)
        /** @brief 이 객체가 내준 구독입니다(믹스인 상속 대신 합성). 풀리면 `releaseSubscription` 이 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        Subscription::Target<uint64> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &MessageBroker::releaseSubscription, this ) };
    };
} // namespace sw
