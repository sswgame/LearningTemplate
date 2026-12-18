/**
 * @file InboxHub.h
 * @brief 주제를 구독한 받은편지함마다 메시지를 넣어 주는 프로세스 안 배달부입니다. 서버 버스 허브(`LocalServerBusHub`)와 메모리 캐시의 발행(`MemoryCacheDatabase`)이 함께 쓴다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Event/EventBuffer.h"

namespace sw
{
    /**
     * @class InboxHub
     * @brief 받는 쪽마다 받은편지함과 구독 주제 목록을 두고, 주제로 보낸 메시지를 그 주제를 구독한 받은편지함마다 넣습니다.
     * @details 잠금 하나로 모든 호출을 직렬화한다(받는 쪽들이 다른 스레드여도 된다). 이 잠금은 잎 잠금이다: 쥔 채 바깥을 부르지 않고,
     *          `deliver` 의 @p makeMessage 는 메시지를 만들기만 한다. 그래서 주인이 제 잠금을 쥔 채 `deliver` 를 불러도(메모리 캐시: 데이터 잠금 → 허브 잠금)
     *          거꾸로 잡는 길이 없다. Valkey pub/sub 의 채널 구독과 같은 모양이다. 해제 델리게이트가 주소를 들어 복사 · 이동하지 않고, 받는 쪽보다 오래 산다.
     * @tparam TMessage 받은편지함에 쌓는 메시지. 이동만 되는 형식도 된다
     */
    template <typename TMessage>
    class InboxHub
    {
    public:
        InboxHub()
            : _mutex{}
            , _mapInbox{}
            , _inboxIDAllocator{}
        {
        }

        InboxHub( const InboxHub& )            = delete;
        InboxHub& operator=( const InboxHub& ) = delete;

        /** @brief 받은편지함을 만들고 그 구독을 돌려줍니다. 구독이 사라지면 받은편지함과 그 주제 구독을 지웁니다. 번호는 @p outInboxID 로 받아 아래 함수에 넘깁니다. */
        [[nodiscard]] Subscription registerInbox( uint64& outInboxID )
        {
            {
                ScopedLock<mutex> lock{ _mutex };
                outInboxID            = _inboxIDAllocator.allocate();
                _mapInbox[outInboxID] = Inbox{};
            }
            return _subscriptions.issue( outInboxID );
        }

        void subscribe( uint64 inboxID, string_view topic )
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        inboxIt = _mapInbox.find( inboxID );
            if ( inboxIt == _mapInbox.end() )
                return;
            VectorUtil::addUnique( inboxIt->second._listTopic, topic );
        }

        void unsubscribe( uint64 inboxID, string_view topic )
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        inboxIt = _mapInbox.find( inboxID );
            if ( inboxIt == _mapInbox.end() )
                return;
            VectorUtil::removeIf( inboxIt->second._listTopic, [&topic]( const string& subscribed )
            { return subscribed == topic; } );
        }

        /**
         * @brief @p topic 을 구독한 받은편지함마다 `makeMessage()` 가 만든 메시지를 넣습니다. 받은 수입니다.
         * @details 메시지는 받은편지함마다 새로 만든다(받는 쪽마다 제 사본을 꺼낸다). @p makeMessage 는 잠금 안에서 불리므로 메시지만 만든다.
         */
        template <typename TMakeMessage>
        int32 deliver( string_view topic, const TMakeMessage& makeMessage )
        {
            ScopedLock<mutex> lock{ _mutex };
            int32             receiverCount = 0;
            for ( auto& [inboxID, inbox] : _mapInbox )
            {
                (void)inboxID;
                if ( VectorUtil::contains( inbox._listTopic, topic ) == false )
                    continue;
                inbox._messageBuffer.push( makeMessage() );
                ++receiverCount;
            }
            return receiverCount;
        }

        /** @brief 받은편지함 @p inboxID 에 온 메시지를 @p outListMessage 뒤에 붙이고 비웁니다. 붙인 수입니다(없는 받은편지함이면 0). */
        int32 takeMessages( uint64 inboxID, vector<TMessage>& outListMessage )
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        inboxIt = _mapInbox.find( inboxID );
            if ( inboxIt == _mapInbox.end() )
                return 0;
            return static_cast<int32>( inboxIt->second._messageBuffer.moveAllTo( outListMessage ) );
        }

    private:
        struct Inbox
        {
            EventBuffer<TMessage> _messageBuffer{};
            vector<string>        _listTopic{};
        };

        /** @brief 받은편지함 @p id 의 구독이 풀렸습니다. 받은편지함을 지웁니다. */
        void releaseSubscription( uint64 id )
        {
            ScopedLock<mutex> lock{ _mutex };
            _mapInbox.erase( id );
        }

    private:
        mutable mutex                          _mutex;
        unordered_map<uint64, Inbox> _mapInbox SW_GUARDED_BY( _mutex );
        IDAllocator<uint64> _inboxIDAllocator  SW_GUARDED_BY( _mutex );
        /** @brief 이 객체가 내준 구독입니다(믹스인 상속 대신 합성). 풀리면 `releaseSubscription` 이 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        SubscriptionList<> _subscriptions{ SW_DELEGATE_METHOD( SubscriptionList<>::ReleaseFunction, &InboxHub::releaseSubscription, this ) };
    };
} // namespace sw
