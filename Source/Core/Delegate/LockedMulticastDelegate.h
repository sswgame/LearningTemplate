/**
 * @file LockedMulticastDelegate.h
 * @brief 여러 스레드가 등록 · 해제 · 방송하는 멀티캐스트입니다(로그 리스너 · 언어 바뀜 알림). 등록 목록을 잠금 · 불변 사본 · 리스너별 호출 수로 지킵니다.
 * @details - 방송은 잠금 안에서 불변 사본의 참조만 잡고 잠금 밖에서 부릅니다. 리스너가 다시 등록 · 해제 · 방송해도 잠금을 쥔 채 남의 코드로 들어가지 않습니다.
 *            사본은 목록이 바뀐 뒤 첫 방송이 한 번 짓습니다(걸기 · 풀기마다 짓지 않아 N 번 걸어도 복사는 방송 때 한 번이다).
 *          - 리스너마다 풀림 표시와 지금 그 리스너를 부르는 중인 방송 수를 둡니다. 방송은 수를 올린 뒤 표시를 보고, 해제는 표시를 세운 뒤 수를 봅니다.
 *            그래서 해제가 돌아온 뒤에는 어느 스레드도 그 리스너를 부르지 않습니다 — 사본에 남아 있어도 건너뛰고, 부르는 중이면 해제가 끝날 때까지 기다립니다
 *            (편집기 콘솔 패널 파괴 · 모듈 언로드 뒤). 기다리는 대상이 그 리스너 하나라, 두 스레드가 서로의 방송 안에서 상대 출처의 다른 구독을 풀어도 멈추지 않습니다
 *            (방송 전체를 기다리던 때는 서로를 끝없이 기다렸다). 서로 지금 실행 중인 리스너를 푸는 것만은 풀 수 없는 기다림이라 `kReleaseWaitReportMs` 마다 경고합니다.
 *          - 이 출처를 방송 중인 스레드가 해제하면 자기가 부르는 중일 수 있어 기다리지 않습니다. 그때 리스너(붙잡은 값)는 마지막 사본이 놓일 때 지워집니다.
 *          - 소멸은 다른 스레드에서 진행 중인 해제(그 안의 기다림 포함)가 끝난 뒤 멤버를 지웁니다(`SubscriptionSource::closeSubscriptions`).
 *          - 한 스레드 안의 알림은 `MulticastDelegate` 를 씁니다. 이것은 스레드 안전을 더한 같은 가족입니다(언리얼 `TTSMulticastDelegate` 와 같은 자리).
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /** @brief 시그니처별로 특수화하는 스레드 안전 멀티캐스트 델리게이트의 구현입니다. 이름(`LockedMulticastDelegate`)은 닫기를 맡는 래퍼의 별칭입니다. */
    template <typename Signature>
    class LockedMulticastDelegateImpl;
    template <typename Signature>
    using LockedMulticastDelegate = SubscriptionSourceOf<LockedMulticastDelegateImpl<Signature>>;

    /**
     * @class LockedMulticastDelegateImpl
     * @brief 등록은 `add` 가 돌려주는 `Subscription` 이 소유합니다. 어느 스레드에서나 등록 · 해제 · 방송할 수 있습니다. 복사 · 이동은 막혀 있습니다(주인의 멤버로 둔다).
     */
    template <typename R, typename... Args>
    class LockedMulticastDelegateImpl<R( Args... )> : public SubscriptionSource
    {
    public:
        using delegate_type = Delegate<R( Args... )>;

    private:
        /**
         * @brief 등록 하나입니다. 목록과 방송 사본이 함께 들어, 풀림 표시와 호출 수가 사본마다 갈리지 않습니다.
         * @details `_delegate` 는 부르는 방송이 없고 다시 생기지도 않을 때만 지운다(기다린 해제, 또는 마지막 참조가 놓일 때).
         */
        struct Listener
        {
            uint64         _id;        ///< 구독 번호. 목록에 넣기 전에 출처 잠금 안에서 정한다
            delegate_type  _delegate;  ///< 부를 델리게이트
            MemoryTag      _memoryTag; ///< 구독한 때의 할당 태그. 부르는 동안 건다(`resolveSubscriberMemoryTag`)
            atomic<uint32> _callCount; ///< 지금 이 리스너를 부르는 중인 방송 수. 풀림 표시를 보기 전에 올린다
            atomic<bool>   _bReleased; ///< 풀렸다. 사본에 남아 있어도 방송이 부르지 않는다

            explicit Listener( delegate_type&& newDelegate )
                : _id{ 0 }
                , _delegate{ std::move( newDelegate ) }
                , _memoryTag{ Memory::getCurrentMemoryTag() }
                , _callCount{ 0 }
                , _bReleased{ false }
            {
            }
        };

        using ListenerList = vector<shared_ptr<Listener>>;

    public:
        /** @brief 해제가 실행 중인 리스너를 기다리는 한 번의 잠듦(ms)과 알림 주기입니다. 기다림은 끝날 때까지 하고, 오래 걸리면 멈춘 리스너일 수 있다고 주기마다 알린다. */
        static constexpr uint32 kReleaseWaitStepMs   = 10;
        static constexpr uint32 kReleaseWaitReportMs = 10000; ///< 기다림이 이만큼 이어지면 알린다(포기하지 않는다)

        LockedMulticastDelegateImpl()
            : SubscriptionSource{}
            , _mutex{}
            , _listListener{}
            , _idAllocator{}
            , _pSnapshot{}
            , _bBound{ SW_FALSE }
        {
        }
        LockedMulticastDelegateImpl( const LockedMulticastDelegateImpl& )            = delete;
        LockedMulticastDelegateImpl& operator=( const LockedMulticastDelegateImpl& ) = delete;
        LockedMulticastDelegateImpl( LockedMulticastDelegateImpl&& )                 = delete;
        LockedMulticastDelegateImpl& operator=( LockedMulticastDelegateImpl&& )      = delete;

    protected:
        /** @brief 닫기는 래퍼(`SubscriptionSourceOf`)가 먼저 한다 — 다른 스레드에서 진행 중인 해제(그 안의 기다림 포함)가 끝난 뒤 멤버가 사라진다. */
        ~LockedMulticastDelegateImpl() = default;

    public:
        /** @brief 델리게이트를 등록하고 그 등록을 소유하는 구독을 돌려줍니다. 비어 있으면 빈 구독입니다. */
        [[nodiscard]] Subscription add( delegate_type newDelegate )
        {
            if ( newDelegate.isBound() == false )
                return {};
            shared_ptr<Listener> pListener = sw::make_shared<Listener>( std::move( newDelegate ) ); // 할당은 잠금 밖에서
            scoped_lock<mutex>   lock{ _mutex };
            const uint64         id = _idAllocator.allocate();
            pListener->_id          = id;
            _listListener.push_back( std::move( pListener ) );
            _pSnapshot.reset();
            _bBound.store( true, std::memory_order_release );
            return issueSubscription( id );
        }

        /** @brief 하나라도 등록돼 있으면 true 입니다. 잠금 없이 읽습니다(방송 전에 비싼 인자를 만들지 정할 때 쓴다). */
        bool isBound() const { return _bBound.load( std::memory_order_acquire ); }

        /** @brief 등록된 델리게이트를 모두 부릅니다(잠금 밖에서, 등록 순서). 어느 스레드에서나 부를 수 있습니다. 방송이 시작된 뒤 풀린 리스너는 건너뜁니다. */
        void broadcast( Args... args )
        {
            shared_ptr<ListenerList> pSnapshot;
            {
                scoped_lock<mutex> lock{ _mutex };
                if ( _listListener.empty() )
                    return;
                if ( _pSnapshot == nullptr ) // 목록이 바뀐 뒤 첫 방송만 사본을 짓는다
                    _pSnapshot = sw::make_shared<ListenerList>( _listListener );
                pSnapshot = _pSnapshot;
            }
            const ScopedBroadcast scope{ *this };
            for ( const shared_ptr<Listener>& pListener : *pSnapshot )
            {
                Listener& listener = *pListener;
                // 수를 올린 뒤에 풀림 표시를 본다. 해제는 표시를 세운 뒤에 수를 본다 — 둘 가운데 하나는 반드시 상대를 본다.
                listener._callCount.fetch_add( 1, std::memory_order_seq_cst );
                if ( listener._bReleased.load( std::memory_order_seq_cst ) == false )
                {
                    const ScopedMemoryTag memoryScope{ resolveSubscriberMemoryTag( listener._memoryTag ) };
                    listener._delegate( args... );
                }
                const bool bLastCall = listener._callCount.fetch_sub( 1, std::memory_order_seq_cst ) == 1;
                if ( bLastCall && listener._bReleased.load( std::memory_order_seq_cst ) )
                    Futex::wakeAll( listener._callCount ); // 풀린 리스너만 깨운다 — 평소 방송에는 시스템 콜이 없다
            }
        }

        /**
         * @brief 부른 때 등록돼 있던 것을 모두 해제합니다. 남은 구독은 무효가 됩니다(종료 · 비우기). 해제처럼 다른 스레드가 부르는 중인 리스너가 돌아올 때까지 기다립니다.
         * @details 기다리는 동안 항목과 구독을 목록에 둔다. 먼저 비우면 겹친 구독 해제가 제 리스너를 찾지 못해, 실행 중인 리스너를 두고 돌아간다.
         */
        void removeAll()
        {
            ListenerList listRemoved;
            {
                scoped_lock<mutex> lock{ _mutex };
                if ( _listListener.empty() )
                    return;
                listRemoved = _listListener;
                for ( const shared_ptr<Listener>& pListener : listRemoved )
                {
                    pListener->_bReleased.store( true, std::memory_order_seq_cst );
                }
                _bBound.store( false, std::memory_order_release );
            }
            if ( isInBroadcastOnThisThread() == false ) // `releaseSubscription` 과 같은 까닭
            {
                for ( const shared_ptr<Listener>& pListener : listRemoved )
                {
                    waitForCalls( *pListener );
                }
            }
            const uint64       lastRemovedID = listRemoved.back()->_id; // 번호는 늘기만 한다. 기다리는 사이 더해진 것은 이보다 크다
            scoped_lock<mutex> lock{ _mutex };
            (void)VectorUtil::removeIf( _listListener, [lastRemovedID]( const shared_ptr<Listener>& pListener )
            { return pListener->_id <= lastRemovedID; } );
            if ( _listListener.empty() )
            {
                detachAllSubscriptions();
            }
            else
            {
                for ( const shared_ptr<Listener>& pListener : listRemoved )
                {
                    detachSubscription( pListener->_id );
                }
            }
            _pSnapshot.reset();
            _bBound.store( _listListener.empty() == false, std::memory_order_release );
        }

    protected:
        /** @brief 구독 @p id 가 풀렸습니다. 리스너를 떼고, 다른 스레드가 그 리스너를 부르는 중이면 끝나기를 기다립니다. */
        void releaseSubscription( uint64 id ) override
        {
            optional<shared_ptr<Listener>> removed;
            {
                scoped_lock<mutex> lock{ _mutex };
                removed = VectorUtil::extractBy<&Listener::_id>( _listListener, id );
                if ( removed.has_value() == false )
                    return; // `removeAll` 이 부르는 방송을 기다린 뒤 비웠다
                _pSnapshot.reset();
                _bBound.store( _listListener.empty() == false, std::memory_order_release );
            }
            Listener& listener = **removed;
            listener._bReleased.store( true, std::memory_order_seq_cst );
            if ( isInBroadcastOnThisThread() ) // 이 출처를 방송 중인 스레드는 자기가 부르는 중일 수 있다(자기를 기다리게 된다)
                return;
            waitForCalls( listener );
            // 부르는 방송이 없고 다시 생기지도 않는다. 사본이 리스너를 아직 들고 있어도 붙잡은 값은 해제가 돌아오기 전에 지운다(모듈 언로드 뒤에 남지 않는다).
            listener._delegate = delegate_type{};
        }

    private:
        /** @brief 풀린 리스너 @p listener 를 부르는 중인 방송이 모두 돌아올 때까지 기다립니다. */
        static void waitForCalls( Listener& listener )
        {
            // 끝날 때까지 기다린다. 포기하고 돌아가면 해제한 리스너(그 객체)가 아직 실행 중이다. 오래 걸리면 주기마다 알린다.
            uint32 waitedMs = 0;
            for ( ;; )
            {
                const uint32 callCount = listener._callCount.load( std::memory_order_seq_cst );
                if ( callCount == 0 )
                    return;
                (void)Futex::waitFor( listener._callCount, callCount, kReleaseWaitStepMs ); // 0 이 될 때만 깨우므로 한 번에 짧게 잔다
                waitedMs += kReleaseWaitStepMs;
                if ( waitedMs >= kReleaseWaitReportMs )
                {
                    SW_LOW_LEVEL_WARNING( "Still waiting for a removed listener to return - the listener may be blocked" );
                    waitedMs = 0;
                }
            }
        }

    private:
        mutable mutex                       _mutex;                  ///< 목록 · 사본을 지키는 잎 잠금(남의 코드를 부르는 동안 쥐지 않는다)
        ListenerList _listListener          SW_GUARDED_BY( _mutex ); ///< 등록 순서의 리스너
        IDAllocator<uint64> _idAllocator    SW_GUARDED_BY( _mutex ); ///< 구독 번호
        shared_ptr<ListenerList> _pSnapshot SW_GUARDED_BY( _mutex ); ///< 방송이 잡는 사본(만든 뒤 고치지 않는다). 목록이 바뀌면 비우고 다음 방송이 다시 짓는다
        atomic<bool>                        _bBound;                 ///< `isBound` — 잠금 없이 읽는다
    };

    /** @brief 배포에 없는 개발 알림(`LockedMulticastDelegate<build::PresentInDev<R( Args... )>>`)입니다. 듣는 쪽이 없어 `add` 는 빈 구독이고 `broadcast` 는 아무것도 하지 않는다. */
    template <typename R, typename... Args>
    class LockedMulticastDelegateImpl<build::AbsentInShipping<R( Args... )>> : public SubscriptionSource
    {
    public:
        [[nodiscard]] Subscription add( const Delegate<R( Args... )>& ) { return {}; }
        void                       broadcast( Args... ) {}

    protected:
        ~LockedMulticastDelegateImpl() = default;
        void releaseSubscription( uint64 ) override {}
    };
} // namespace sw
