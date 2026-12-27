#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        constexpr int32 kChannelDispatchTableReserve = 16;
    } // namespace

    EventBase::EventBase()
        : _pNext{ nullptr }
    {
    }

    EventBase::~EventBase() = default;

    EventDispatcherSubsystem::EventDispatcherSubsystem()
        : _busSpinLock{}
        , _queueSpinLock{}
        , _mapChannelDispatchTable{}
        , _mapChannelQueue{}
        , _busThreadID{}
        , _listDispatchChannel{}
        , _arrFrameAllocator{ LinearAllocator{ LinearAllocator::kDefaultCapacity }, LinearAllocator{ LinearAllocator::kDefaultCapacity } }
        , _arrListOverflowAllocation{}
        , _activeAllocatorIndex{ 0 }
        , _bDispatching{ SW_FALSE }
    {
    }

    EventDispatcherSubsystem::~EventDispatcherSubsystem()
    {
        // 큐에 남은 이벤트도 파괴해야 한다. 아레나를 그냥 놓으면 멤버가 가진 힙 메모리가 샌다.
        // 파괴되는 객체라 잠금을 다툴 상대가 없다. `_queueSpinLock` 없이 떼어 내는 유일한 곳이다.
        destroyEvents( detachQueuedEvents() );
    }

    void EventDispatcherSubsystem::attachBusThread()
    {
        // 이미 주인이 있으면 그대로다 — 큐를 비우는 스레드는 하나로 정해져 있다.
        thread::id unbound{};
        (void)_busThreadID.compare_exchange_strong( unbound, ThreadUtil::getCurrentThreadID(), std::memory_order_acq_rel );
    }

    bool EventDispatcherSubsystem::isBusThread() const
    {
        // 아직 아무도 큐를 비우지 않았으면 주인이 없다. 시작할 때 구독 · 발행부터 하는 것은 정상이다.
        const thread::id owner = _busThreadID.load( std::memory_order_acquire );
        return owner == thread::id{} || owner == ThreadUtil::getCurrentThreadID();
    }

    void EventDispatcherSubsystem::assertBusThread() const
    {
#if defined( SW_DO_CHECKS )
        SW_LOG_ASSERT( isBusThread(),
                       "The EventDispatcherSubsystem bus (subscribe/Subscription release/publish/processEvents/clear) "
                       "may only be used on the thread that calls processEvents. "
                       "To send an event from another thread, use push." );
#endif
    }

    EventBase* EventDispatcherSubsystem::detachQueuedEvents()
    {
        // 채널 사슬을 하나로 이어 넘긴다. 버리는 쪽은 차례를 보지 않는다.
        EventBase* pHead = nullptr;
        EventBase* pTail = nullptr;
        for ( auto& [channel, list] : _mapChannelQueue )
        {
            if ( list._pHead == nullptr )
                continue;
            if ( pTail != nullptr )
                pTail->_pNext = list._pHead;
            else
                pHead = list._pHead;
            pTail = list._pTail;
            list  = ChannelEventList{};
        }
        return pHead;
    }

    void EventDispatcherSubsystem::destroyEvents( EventBase* pHead )
    {
        // 이벤트는 프레임 아레나에 placement new 로 올라간다. 아레나를 되감으면 메모리만 돌아올 뿐 소멸자는 불리지
        // 않으므로, `sw::string` 같은 멤버가 가진 힙 메모리는 그대로 남는다(게임플레이 이벤트는 대부분 문자열을 가진다).
        // `processEvents` 는 브로드캐스트 뒤에, `discardQueuedEvents` · `clear()` · 소멸자는 여기서 이 일을 한다.
        while ( pHead != nullptr )
        {
            EventBase* pNext = pHead->_pNext;
            pHead->~EventBase();
            pHead = pNext;
        }
    }

    void EventDispatcherSubsystem::processEvents()
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 구독자는 구독한 때의 용도로 돈다(`resolveSubscriberMemoryTag`)
        attachBusThread();
        assertBusThread();
        // 콜백 안에서 다시 부르면 안쪽 차례가 아레나를 되감아, 바깥이 아직 나눠 주는 이벤트 메모리를 다음 이벤트가 덮는다.
        if ( _bDispatching )
        {
            SW_LOG_ASSERT( false, "EventDispatcherSubsystem::processEvents was re-entered from an event callback - use push to defer to the next frame." );
            return;
        }
        vector<pair<hashed_string, EventBase*>>& listActiveChannel = _listDispatchChannel; // 프레임마다 새로 할당하지 않는다(재진입은 위에서 막았다)
        listActiveChannel.clear();
        BLOCK( "Swap Event Queues" )
        {
            ScopedLock<SpinLock> lock{ _queueSpinLock };
            const int32          currentAllocIndex = _activeAllocatorIndex.load( std::memory_order_relaxed );
            const int32          newAllocIndex     = ( currentAllocIndex + 1 ) % 2;
            // 생산자가 넘어올 칸은 지난 처리 뒤 아무도 쓰지 않았다(그 이벤트는 그 처리에서 소멸했다) — 저장소를 여기서, 잠금 안에서 비운다.
            // 처리가 끝난 뒤 잠금 밖에서 비우면 "그 칸은 버스 스레드만 만진다" 는 약속이 형식(SW_GUARDED_BY)에 담기지 않는다.
            _arrListOverflowAllocation[newAllocIndex].clear(); // 블록은 목록이 소유한다
            _arrFrameAllocator[newAllocIndex].reset();
            _activeAllocatorIndex.store( newAllocIndex, std::memory_order_relaxed );

            for ( auto& [channel, list] : _mapChannelQueue )
            {
                if ( list._pHead != nullptr )
                    listActiveChannel.emplace_back( channel, list._pHead );
                list = ChannelEventList{};
            }
        }

        if ( listActiveChannel.empty() )
            return;

        BLOCK( "Dispatch Events" )
        {
            _bDispatching = SW_TRUE;
            for ( auto& [channel, pHead] : listActiveChannel )
            {
                // 같은 타입이 이어지면 앞 이벤트가 찾은 멀티캐스트를 다시 쓴다(잠금 · 조회 · 참조 수 증감을 이벤트마다 하지 않는다).
                // 찾은 칸은 나눠 주는 동안 사라지지 않는다 — 표를 지우는 `clear` 는 이 안에서 막혀 있고 구독 해제는 칸을 남긴다.
                // 못 찾은 타입은 다시 찾는다 — 콜백이 그 타입을 새로 구독했을 수 있다.
                shared_ptr<ChannelMulticast> pMulticast;
                EventTypeID                  multicastType{ 0 };
                for ( EventBase* pEvent = pHead; pEvent != nullptr; )
                {
                    const EventTypeID eventType = pEvent->getEventType();
                    if ( pMulticast == nullptr || multicastType != eventType )
                    {
                        ScopedLock<SpinLock> lock{ _busSpinLock };
                        auto                 iter = _mapChannelDispatchTable.find( ChannelTypeKey{ channel, eventType } );
                        pMulticast                = iter != _mapChannelDispatchTable.end() ? iter->second : nullptr;
                        multicastType             = eventType;
                    }

                    if ( pMulticast != nullptr )
                        pMulticast->broadcast( *pEvent );

                    EventBase* pNextEvent = pEvent->_pNext;
                    pEvent->~EventBase();
                    pEvent = pNextEvent;
                }
            }
            listActiveChannel.clear();
            _bDispatching = SW_FALSE;
        }
    }

    Subscription EventDispatcherSubsystem::subscribeErased( hashed_string channel, EventTypeID type, const Delegate<void( const EventBase& )>& delegate )
    {
        assertBusThread();
        // `add` 를 잠금 안에서 한다 — 잠금이 맵 조회까지만 걸리면 같은 이벤트를 두 스레드가 동시에 구독할 때 멀티캐스트의 벡터가 경쟁한다.
        ScopedLock<SpinLock> lock{ _busSpinLock };
        return getOrCreateChannelLocked( channel, type )->add( delegate );
    }

    void EventDispatcherSubsystem::publishErased( hashed_string channel, EventTypeID type, const EventBase& eventRef )
    {
        assertBusThread();
        shared_ptr<ChannelMulticast> pMulticast;
        {
            // 찾기만 한다. 구독자가 없는 (채널, 타입)에 발행할 때마다 빈 칸을 만들면 표가 발행한 이름 수만큼 자란다.
            ScopedLock<SpinLock> lock{ _busSpinLock };
            const auto           iter = _mapChannelDispatchTable.find( ChannelTypeKey{ channel, type } );
            if ( iter != _mapChannelDispatchTable.end() )
                pMulticast = iter->second;
        }
        if ( pMulticast != nullptr )
            pMulticast->broadcast( eventRef );
    }

    shared_ptr<EventDispatcherSubsystem::ChannelMulticast> EventDispatcherSubsystem::getOrCreateChannelLocked( hashed_string channel, EventTypeID type )
    {
        shared_ptr<ChannelMulticast>& pMulticast = _mapChannelDispatchTable[ChannelTypeKey{ channel, type }];
        if ( pMulticast == nullptr )
            pMulticast = sw::make_shared<ChannelMulticast>();
        return pMulticast;
    }

    size_t EventDispatcherSubsystem::getSubscriberCount() const
    {
        ScopedLock<SpinLock> lock{ _busSpinLock };
        size_t               count = 0;
        for ( const auto& [key, pMulticast] : _mapChannelDispatchTable )
        {
            count += pMulticast->getCount();
        }
        return count;
    }

    void EventDispatcherSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Ended )
            discardQueuedEvents(); // 구독은 건 쪽이 푼다. 앞 게임이 넣고 아직 나누지 않은 이벤트만 버린다
    }

    void EventDispatcherSubsystem::discardQueuedEvents()
    {
        assertBusThread();
        EventBase* pHead = nullptr;
        {
            ScopedLock<SpinLock> lock{ _queueSpinLock };
            pHead = detachQueuedEvents();
        }
        // 소멸자는 잠금 밖에서 부른다. 이벤트의 소멸자가 다시 `push` 하면 재귀하지 않는 `_queueSpinLock` 에서 멈춘다.
        // 떼어 낸 이벤트가 든 아레나는 다음 `processEvents` 가 칸을 바꾼 뒤에야 되감기므로(버스 스레드) 그동안 메모리는 그대로다.
        destroyEvents( pHead );
    }

    const utf8* EventDispatcherSubsystem::findGameInstanceStateName() const
    {
        ScopedLock<SpinLock> lock{ _queueSpinLock };
        for ( const auto& [channel, list] : _mapChannelQueue )
        {
            if ( list._pHead != nullptr )
                return "queued events";
        }
        return nullptr;
    }

    void EventDispatcherSubsystem::clear()
    {
        assertBusThread();
        // 나눠 주는 중에 아레나를 풀면 바깥 `processEvents` 가 풀린 이벤트를 읽는다(`processEvents` 재진입과 같은 결함).
        if ( _bDispatching )
        {
            SW_LOG_ASSERT( false, "EventDispatcherSubsystem::clear was called from an event callback." );
            return;
        }
        BLOCK( "Clear Bus Handlers" )
        {
            ScopedLock<SpinLock> lock{ _busSpinLock };
            _mapChannelDispatchTable.clear();
            _mapChannelDispatchTable.reserve( kChannelDispatchTableReserve );
        }

        BLOCK( "Clear Event Queues" )
        {
            EventBase* pHead = nullptr;
            {
                ScopedLock<SpinLock> lock{ _queueSpinLock };
                pHead = detachQueuedEvents();
            }
            destroyEvents( pHead ); // 잠금 밖에서(`discardQueuedEvents` 와 같은 까닭)

            ScopedLock<SpinLock> lock{ _queueSpinLock };
            // 소멸자나 다른 스레드가 그 사이에 넣은 이벤트가 있으면 그것이 든 아레나를 풀 수 없다. 그 이벤트는 큐에 남고 아레나는 다음 `processEvents` 가 되감는다.
            const bool bHasQueuedEvent = ContainerUtil::containsIf( _mapChannelQueue, []( const auto& entry )
            { return entry.second._pHead != nullptr; } );
            if ( bHasQueuedEvent == false )
            {
                _mapChannelQueue.clear();
                _arrListOverflowAllocation[0].clear();
                _arrListOverflowAllocation[1].clear();
                _arrFrameAllocator[0].clear();
                _arrFrameAllocator[1].clear();
            }
        }
    }
} // namespace sw
