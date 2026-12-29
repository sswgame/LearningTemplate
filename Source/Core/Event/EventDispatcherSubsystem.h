/**
 * @file EventDispatcherSubsystem.h
 * @brief 발행-구독(publish-subscribe) 방식의 중앙 이벤트 디스패처입니다.
 * @details 채널별로 이벤트를 브로드캐스트할 수 있고, 즉시 발행(publish)과 큐에 넣었다가 나중에 발행하는 방식(push)을 모두 지원합니다.
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Event/EventBase.h"
#include "Core/Memory/LinearAllocator.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) EventDispatcherSubsystem — subscribe / publish(즉시) / push(프레임 큐) / processEvents
    //    채널 + 타입별 멀티캐스트. 기본 채널은 빈 hashed_string
    // ------------------------------------------------------------------------------
    /**
     * @class EventDispatcherSubsystem
     * @brief 채널 기반 멀티캐스트 이벤트 전달자입니다.
     *
     * @details 스레드 계약이 두 쪽으로 나뉩니다. 섞어 쓰면 안 됩니다.
     *
     *          | 쪽 | 함수 | 부를 수 있는 스레드 |
     *          | --- | --- | --- |
     *          | 큐 | `push` | 아무 스레드 |
     *          | 버스 | `subscribe` · 구독(`Subscription`)의 해제 · `publish` · `processEvents` · `clear` | 소유 스레드만 |
     *
     *          큐 쪽은 `_queueSpinLock` 과 프레임 아레나가 온전히 지킵니다. 워커 스레드가 이벤트를 넣으면, 소유 스레드가
     *          프레임마다 `processEvents` 로 꺼내 브로드캐스트합니다. 이 클래스는 실제로 이렇게 쓰입니다(`Engine::update`
     *          이 프레임마다 한 번 꺼냅니다).
     *
     *          버스 쪽이 소유 스레드 전용인 이유는 `broadcast` 가 잠금 밖에서 돌기 때문입니다. 콜백이 다시 구독 · 해제 ·
     *          발행을 부를 수 있어야 하는데 `SpinLock` 은 재귀 잠금이 아니므로, 잠금을 잡은 채로 콜백을 부를 수 없습니다
     *          (`processEvents` 도 같은 이유로 엔트리만 잠금 안에서 복사해 옵니다). 같은 스레드의 재진입은
     *          `MulticastDelegate` 가 처리합니다. broadcast 중의 `remove` 는 그 자리에서 무효화하고, 삭제는 broadcast 가
     *          끝난 뒤로 미룹니다. 다른 스레드가 끼어드는 것만 막을 수 없어서, 막는 대신 **계약으로 정하고 디버그
     *          빌드에서 확인합니다.**
     *
     * @note 스냅샷을 브로드캐스트하는 방법도 있지만, 그러면 콜백이 자신을 해제해도 사본이 계속 호출되어 같은 스레드
     *       안에서의 안전성이 깨집니다. 잠금을 재귀로 바꿔 broadcast 전체를 감싸는 방법은, 임의의 콜백이 도는 내내 다른
     *       스레드를 세워 둡니다. 제대로 열려면 reader-writer 방식으로 다시 설계해야 합니다.
     */
    class SW_API EventDispatcherSubsystem final : public Subsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 구독은 건 쪽이 복원 때 다시 걸고, 큐는 키를 찍기 전에 비운다(`ControlSceneRewindTarget::captureKey`)
        /** @brief 서브시스템 이름입니다. 초기화 · 종료할 것이 없고 수명(서비스 범위 — 엔진 범위보다 먼저 서고 나중에 사라진다)만 컬렉션이 정한다. */
        SW_SUBSYSTEM_NAME( "Event", MemoryTag::EngineMisc );

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;

        /** @brief 버스와 큐 락, 더블 버퍼 아레나를 준비합니다. */
        EventDispatcherSubsystem();
        /** @brief 구독과 대기 큐를 비웁니다. */
        ~EventDispatcherSubsystem() override;

        /** @brief 기본 채널에서 이벤트 @p T 를 @p pObject 의 멤버 함수 @p Method 로 구독합니다. 돌려준 구독이 사라지면 해제됩니다. */
        template <typename T, auto Method, typename Class>
        [[nodiscard]] Subscription subscribe( Class* pObject )
        {
            return subscribe<T, Method>( getDefaultChannel(), pObject );
        }

        /**
         * @brief 지정한 채널에서 이벤트 @p T 를 @p pObject 의 멤버 함수 @p Method 로 구독합니다. 돌려준 구독이 사라지면 해제됩니다.
         * @details 채널은 타입을 지운 멀티캐스트(`ChannelMulticast`) 하나이고 그 코드는 Core 에만 있다 — 구체 타입으로 바꾸는 일은 구독자 쪽 함수(`dispatchToMethod`)가 한다.
         *          그래서 채널 표가 이벤트 타입을 처음 만진 모듈의 코드를 가리키지 않아, 모듈을 내려도 채널은 그대로다(구독자의 델리게이트만 떼어진다).
         *          해제(구독의 소멸)는 버스 함수라 소유 스레드에서 합니다. `clear` 가 채널을 지우면 구독도 무효가 됩니다.
         */
        template <typename T, auto Method, typename Class>
        [[nodiscard]] Subscription subscribe( const hashed_string& channel, Class* pObject )
        {
            constexpr auto kDispatch = &dispatchToMethod<T, Method, Class>;
            return subscribeErased( channel, T::kType, SW_DELEGATE_METHOD( Delegate<void( const EventBase& )>, kDispatch, pObject ) );
        }

        /** @brief 기본 채널에서 이벤트 @p T 를 함수 객체 @p callable(`void( const T& )`)로 구독합니다. 함수 객체는 델리게이트 인라인 버퍼에 들어야 한다. */
        template <typename T, typename TCallable>
        [[nodiscard]] Subscription subscribe( const TCallable& callable )
        {
            return subscribe<T>( getDefaultChannel(), callable );
        }

        /** @brief 지정한 채널에서 이벤트 @p T 를 함수 객체 @p callable 로 구독합니다. 델리게이트를 넘기지 않는다 — 감싸면 델리게이트를 든 람다가 버퍼를 넘는다. */
        template <typename T, typename TCallable>
        [[nodiscard]] Subscription subscribe( const hashed_string& channel, const TCallable& callable )
        {
            static_assert( std::is_invocable_v<const TCallable&, const T&>, "subscribe takes a callable of void( const T& ) - bind members with subscribe<T, &Class::method>( pObject )" );
            return subscribeErased( channel, T::kType, SW_DELEGATE_LAMBDA( Delegate<void( const EventBase& )>, [callable]( const EventBase& eventRef )
            { callable( static_cast<const T&>( eventRef ) ); } ) );
        }

        /** @brief 기본 채널로 이벤트를 즉시 발행합니다. */
        template <typename T>
        void publish( const T& event ) { publish<T>( getDefaultChannel(), event ); }

        /**
         * @brief 지정한 채널로 이벤트를 즉시 발행합니다.
         * @warning `broadcast` 는 잠금 밖에서 돕니다. 콜백이 다시 구독 · 해제 · 발행을 부를 수 있어야 하는데 `SpinLock` 은
         *          재귀 잠금이 아니기 때문입니다(`processEvents` 도 같은 이유로 엔트리만 잠금 안에서 복사해 옵니다). 그래서
         *          발행 중에 다른 스레드가 구독을 바꾸는 것은 안전하지 않습니다. 구독 변경은 발행하는 스레드에서 하거나
         *          프레임 경계로 미루십시오.
         */
        template <typename T>
        void publish( const hashed_string& channel, const T& event )
        {
            publishErased( channel, T::kType, event );
        }

        /** @brief 기본 채널 큐에 넣고, processEvents 때 브로드캐스트합니다. */
        template <typename T>
        void push( const T& event ) { push<T>( getDefaultChannel(), event ); }

        /** @brief 큐에 넣고, processEvents 때 넣은 차례로 브로드캐스트합니다. 차례는 채널을 가리지 않는다 — 다른 채널에 먼저 넣은 이벤트가 먼저 나간다. */
        template <typename T>
        void push( const hashed_string& channel, const T& event )
        {
            // 이벤트의 복사(문자열 · 배열 칸의 힙 할당)는 잠금 밖에서 하고, 잠금 안에서는 아레나 자리로 옮기기만 한다(C-5).
            // 자리를 잠금 밖에서 만들면 그 사이 `processEvents` 가 아레나를 되감을 수 있어 복사본을 먼저 만든다.
            T                    eventCopy( event );
            ScopedLock<SpinLock> lock{ _queueSpinLock };
            const int32          allocIndex = _activeAllocatorIndex.load( std::memory_order_relaxed );

            void* pMemory = _arrFrameAllocator[allocIndex].allocate( sizeof( T ), alignof( T ) );
            if ( pMemory == nullptr )
            {
                // 아레나와 같은 정렬을 지킨다. 할당 실패에 말없이 이벤트를 버리면 구독자는 왜 못 받았는지 알 수 없다.
                MemoryBlock overflowBlock = MemoryBlock::allocateAligned( sizeof( T ), alignof( T ) );
                pMemory                   = overflowBlock.get();
                _arrListOverflowAllocation[allocIndex].push_back( std::move( overflowBlock ) );
            }

            T* pQueuedEvent = sw_placement_new( pMemory ) T( std::move( eventCopy ) );

            if ( _queue._pTail != nullptr )
                _queue._pTail->_pNext = pQueuedEvent;
            else
                _queue._pHead = pQueuedEvent;
            _queue._pTail = pQueuedEvent;
            _listQueuedChannel.push_back( channel );
        }

        /** @brief 큐에 쌓인 이벤트를 모두 브로드캐스트하고 프레임 아레나를 되감습니다. */
        void processEvents();

        /** @brief 큐에 쌓인 이벤트를 나누지 않고 버립니다(구독은 남는다). 버스 스레드에서 부릅니다. 되감기가 버린 시간선의 이벤트를 지우는 자리다. */
        void discardQueuedEvents();

        /** @brief 모든 구독과 큐를 비웁니다. */
        void clear();

        /** @brief 기본 채널 이름을 반환합니다. */
        static const hashed_string& getDefaultChannel()
        {
            static const hashed_string s_defaultChannel{ "DefaultChannel" };
            return s_defaultChannel;
        }

        /**
         * @brief 지금 스레드에서 버스 함수(`publish` 등)를 불러도 되는지 반환합니다. 큐를 비우는 스레드이거나 아직 주인이 없으면 true 입니다.
         * @details 바로 알리고 싶은 쪽이 고르는 기준이다(`GameEventUtil::send`). true 면 `publish`(구독자가 그 자리에서 받는다), 아니면 `push`
         *          (다음 `processEvents`)를 쓴다. 언리얼이 게임 스레드에서는 델리게이트를 바로 부르고 다른 스레드는 게임 스레드 작업으로 넘기는 것과 같은 분기다.
         */
        bool isBusThread() const;

        /** @brief 모든 채널의 구독 수를 반환합니다. */
        size_t getSubscriberCount() const;

    private:
        friend struct EventDispatcherSubsystemTestAccess;

        /**
         * @brief 큐를 비우는(processEvents 하는) 스레드를 현재 스레드로 정합니다. `processEvents` 가 부릅니다.
         * @details 주인을 생성한 스레드가 아니라 큐를 비우는 스레드로 잡는 이유가 있습니다. 이 객체를 어디서 만들었는지는
         *          우연이지만, 프레임마다 큐를 꺼내 브로드캐스트하는 쪽은 설계상 하나로 정해져 있습니다(`Engine::update`).
         *          언리얼의 게임 스레드와 같은 역할입니다.
         */
        void attachBusThread();

        /**
         * @brief 버스 함수가 주인 스레드에서 불렸는지 확인합니다.
         * @details 검사 구성(배포가 아닌 구성) 전용입니다. 배포본에서는 호출이 통째로 사라집니다. `SW_LOG_ASSERT` 는 배포에서도 Error 를
         *          남기므로, `publish` 마다 도는 검사를 그대로 두면 위반했을 때 배포본 로그가 뒤덮입니다. 아직 아무도 큐를
         *          비우지 않았으면(주인이 정해지지 않았으면) 아무 말도 하지 않습니다.
         */
        void assertBusThread() const;

        /**
         * @brief 큐에 남은 이벤트 사슬(`EventBase::_pNext`)을 떼어 넘깁니다. `_queueSpinLock` 을 잡은 채로 부르십시오.
         * @details 소멸자는 여기서 부르지 않는다 — 떼어 낸 쪽이 잠금을 놓은 뒤 `destroyEvents` 로 부른다(소멸자가 다시 `push` 해도 잠금을 다시 잡지 않는다).
         */
        [[nodiscard]] EventBase* detachQueuedEvents() SW_REQUIRES_LOCK( _queueSpinLock );

        /** @brief 사슬 @p pHead 의 이벤트마다 소멸자를 부릅니다. 아레나를 되감으면 메모리만 돌아올 뿐이라 소멸자는 따로 불러야 한다. 잠금 밖에서 부릅니다. */
        static void destroyEvents( EventBase* pHead );

        /** @brief 구독 표의 키(채널, 이벤트 타입)입니다. 해시는 `DefaultHash` 가 `computeHash` 로 고른다. */
        struct ChannelTypeKey
        {
            hashed_string _channel;
            EventTypeID   _type{ 0 }; ///< 0 은 무효다(`EventBase.h`)

            [[nodiscard]] uint64 computeHash() const noexcept { return Hash::compute<HashAlgorithm::Local>( _channel.getHash(), _type ); }
            friend bool          operator==( const ChannelTypeKey& lhs, const ChannelTypeKey& rhs ) noexcept { return lhs._channel == rhs._channel && lhs._type == rhs._type; }
        };

        /**
         * @brief 대기 이벤트 사슬입니다(넣은 차례, `EventBase::_pNext` 로 잇는다).
         * @details 넣기 · 꺼내기 · 세기가 모두 `_queueSpinLock` 안이라 원자값이 아니다. 꼬리를 들어 꺼낸 뒤 뒤집지 않는다.
         */
        struct QueuedEventList
        {
            EventBase* _pHead{ nullptr };
            EventBase* _pTail{ nullptr };
        };

        /** @brief 채널 하나 — 타입을 지운 멀티캐스트입니다. 이 형의 코드는 `EventDispatcherSubsystem.cpp`(Core)에서만 인스턴스화된다. */
        using ChannelMulticast = MulticastDelegate<void( const EventBase& )>;

        /** @brief 지운 이벤트를 @p T 로 바꿔 @p pObject 의 @p Method 를 부릅니다. 델리게이트가 객체 포인터 + 이 함수로 붙는다(`subscribe<T, Method>`). */
        template <typename T, auto Method, typename Class>
        static void dispatchToMethod( Class* pObject, const EventBase& eventRef )
        {
            std::invoke( Method, pObject, static_cast<const T&>( eventRef ) );
        }

        /** @brief 타입을 지운 구독입니다(`subscribe` 의 본체). */
        Subscription subscribeErased( const hashed_string& channel, EventTypeID type, const Delegate<void( const EventBase& )>& delegate );
        /** @brief 타입을 지운 즉시 발행입니다(`publish` 의 본체). */
        void publishErased( const hashed_string& channel, EventTypeID type, const EventBase& eventRef );
        /** @brief 채널 + 타입의 멀티캐스트를 찾거나 만듭니다. `_busSpinLock` 을 잡은 채로 부르십시오. */
        shared_ptr<ChannelMulticast> getOrCreateChannelLocked( const hashed_string& channel, EventTypeID type ) SW_REQUIRES_LOCK( _busSpinLock );

    private:
        mutable SpinLock _busSpinLock;
        mutable SpinLock _queueSpinLock;
        /**
         * @brief (채널, 이벤트 타입) → 멀티캐스트 표입니다. 이 표 하나만 기준입니다.
         * @details 같은 키로 멀티캐스트를 가리키는 표를 따로 두지 말 것 — 항상 함께 쓰이고 함께 비워지는 같은 표를 두 벌 두면,
         *          한쪽만 고친 날 디스패치가 이미 사라진 멀티캐스트를 부르게 됩니다.
         */
        unordered_map<ChannelTypeKey, shared_ptr<ChannelMulticast>> _mapChannelDispatchTable SW_GUARDED_BY( _busSpinLock );
        /**
         * @brief 모든 채널의 대기 이벤트 한 줄과, 이벤트마다의 채널(같은 차례)입니다.
         * @details 채널마다 줄을 따로 두면 채널 사이의 차례가 채널 표의 순회 순서(처음 넣은 채널부터)가 되어, 다른 채널에 먼저 넣은 이벤트가 뒤에 나갔다.
         *          언리얼 · Godot 의 미룬 호출 큐(`MessageQueue`)처럼 넣은 차례 하나로 나눈다.
         */
        QueuedEventList _queue                   SW_GUARDED_BY( _queueSpinLock );
        vector<hashed_string> _listQueuedChannel SW_GUARDED_BY( _queueSpinLock );

        /**
         * @brief 큐를 비우는 스레드입니다. 첫 `processEvents` 가 정합니다. 기본값이면 아직 주인이 없습니다.
         * @details `isBusThread` 가 배포본에서도 묻습니다 — 다른 스레드가 읽으므로 원자값입니다.
         */
        atomic<thread::id> _busThreadID;
        /// `processEvents` 가 꺼낸 이벤트마다의 채널(버스 스레드만 만진다). 큐의 목록과 맞바꿔 프레임마다 새로 할당하지 않는다
        vector<hashed_string> _listDispatchChannel;

        LinearAllocator     _arrFrameAllocator[2] SW_GUARDED_BY( _queueSpinLock );
        vector<MemoryBlock> _arrListOverflowAllocation[2] SW_GUARDED_BY( _queueSpinLock ); ///< 프레임 아레나에 못 담은 이벤트의 블록. 목록이 소유한다
        atomic<int32>       _activeAllocatorIndex;
        uint8               _bDispatching : 1; ///< `processEvents` 가 이벤트를 나눠 주는 중이다. 버스 스레드만 만진다(재진입 막기)

    private:
        SW_SUBSYSTEM_SLOT( EventDispatcherSubsystem, Required, GameVisible );
    };
} // namespace sw
