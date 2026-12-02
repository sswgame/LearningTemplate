/**
 * @file LockedMulticastDelegate.h
 * @brief 여러 스레드가 등록 · 해제 · 방송하는 멀티캐스트입니다(로그 리스너 · 언어 바뀜 알림). 단일 스레드 `MulticastDelegate` 를 잠금 · 불변 사본 · 사본별 진행 수로 감쌉니다.
 * @details - 방송은 잠금 안에서 불변 사본(`Snapshot`)의 참조만 잡고 잠금 밖에서 부릅니다. 리스너가 다시 등록 · 해제 · 방송해도
 *            잠금을 쥔 채 남의 코드로 들어가지 않습니다. 사본은 목록이 바뀔 때만 새로 짓습니다(방송마다 복사하지 않는다).
 *          - 사본마다 그 사본으로 리스너를 부르는 중인 방송 수를 둡니다. 목록이 바뀌어 물러난 사본 가운데 아직 방송이 도는 것은 물러난 목록에 남고,
 *            해제는 물러난 사본 모두의 방송이 끝날 때까지 기다린 뒤 돌아옵니다. 해제가 몇 번 겹쳐도 앞선 방송을 빠뜨리지 않으므로, 해제가 돌아온 뒤
 *            다른 스레드가 사라진 리스너를 부르지 않습니다(편집기 콘솔 패널 파괴 · 모듈 언로드 뒤). 방송 중인 스레드가 해제하면 자기를 기다리게 되므로
 *            기다리지 않습니다. 그 밖에는 끝날 때까지 기다리고(포기하면 사라진 리스너를 앞선 방송이 부른다), 리스너가 멈춰 오래 걸리면
 *            `kRetireWaitReportMs` 마다 경고합니다.
 *          - 소멸은 다른 스레드에서 진행 중인 해제(그 안의 방송 대기 포함)가 끝난 뒤 멤버를 지웁니다(`SubscriptionSource::closeSubscriptions`).
 *          - 한 스레드 안의 알림은 `MulticastDelegate` 를 씁니다. 이것은 그 위에 스레드 안전만 더한 같은 가족입니다(언리얼 `TTSMulticastDelegate` 와 같은 자리).
 */
#pragma once
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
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
        using multicast_type = MulticastDelegate<R( Args... )>;

        /** @brief 바깥 구독 번호와 안쪽 멀티캐스트 항목의 구독 한 쌍입니다. 안쪽 구독을 지우면 항목이 빠진다. */
        struct Entry
        {
            uint64       _id{};
            Subscription _inner;
        };

        /** @brief 방송이 잡는 불변 사본과, 그 사본으로 리스너를 부르는 중인 방송 수입니다. 수는 사본이 현재 사본일 때 잠금 안에서만 오른다. */
        struct Snapshot
        {
            const multicast_type _delegate;
            atomic<uint32>       _inFlight;

            explicit Snapshot( const multicast_type& source )
                : _delegate{ source }
                , _inFlight{ 0 }
            {
            }
        };

    public:
        using delegate_type = Delegate<R( Args... )>;

        /** @brief 해제가 방송을 기다리는 한 번의 잠듦(ms)과 알림 주기입니다. 기다림은 끝날 때까지 하고, 오래 걸리면 멈춘 리스너일 수 있다고 주기마다 알린다. */
        static constexpr uint32 kRetireWaitStepMs   = 10;
        static constexpr uint32 kRetireWaitReportMs = 10000; ///< 기다림이 이만큼 이어지면 알린다(포기하지 않는다)

        LockedMulticastDelegateImpl()
            : SubscriptionSource{}
            , _mutex{}
            , _inner{}
            , _listEntry{}
            , _idAllocator{}
            , _pSnapshot{}
            , _listRetired{}
            , _bBound{ SW_FALSE }
        {
        }
        LockedMulticastDelegateImpl( const LockedMulticastDelegateImpl& )            = delete;
        LockedMulticastDelegateImpl& operator=( const LockedMulticastDelegateImpl& ) = delete;
        LockedMulticastDelegateImpl( LockedMulticastDelegateImpl&& )                 = delete;
        LockedMulticastDelegateImpl& operator=( LockedMulticastDelegateImpl&& )      = delete;

    protected:
        /** @brief 닫기는 래퍼(`SubscriptionSourceOf`)가 먼저 한다 — 다른 스레드에서 진행 중인 해제(그 안의 방송 대기 포함)가 끝난 뒤 멤버가 사라진다. */
        ~LockedMulticastDelegateImpl() override = default;

    public:
        /** @brief 델리게이트를 등록하고 그 등록을 소유하는 구독을 돌려줍니다. 비어 있으면 빈 구독입니다. */
        [[nodiscard]] Subscription add( const delegate_type& newDelegate )
        {
            if ( newDelegate.isBound() == false )
                return {};
            ScopedLock<mutex> lock{ _mutex };
            const uint64      id = _idAllocator.allocate();
            _listEntry.push_back( Entry{ id, _inner.add( newDelegate ) } );
            rebuildSnapshot();
            return issueSubscription( id );
        }

        /** @brief 하나라도 등록돼 있으면 true 입니다. 잠금 없이 읽습니다(방송 전에 비싼 인자를 만들지 정할 때 쓴다). */
        bool isBound() const { return _bBound.load( std::memory_order_acquire ); }

        /** @brief 등록된 델리게이트를 모두 부릅니다(잠금 밖에서, 등록 순서). 어느 스레드에서나 부를 수 있습니다. */
        void broadcast( Args... args )
        {
            shared_ptr<Snapshot> pSnapshot;
            {
                ScopedLock<mutex> lock{ _mutex };
                if ( _pSnapshot == nullptr )
                    return;
                pSnapshot = _pSnapshot;
                pSnapshot->_inFlight.fetch_add( 1, std::memory_order_acq_rel );
            }
            {
                const BroadcastScope scope{ *this };
                pSnapshot->_delegate.broadcastSnapshot( args... );
            }
            if ( pSnapshot->_inFlight.fetch_sub( 1, std::memory_order_acq_rel ) == 1 )
                Futex::wakeAll( pSnapshot->_inFlight ); // 이 사본의 마지막 방송이다. 기다리는 해제를 깨운다
        }

        /** @brief 모두 해제합니다. 남은 구독은 무효가 됩니다(종료 · 비우기). 진행 중인 방송은 기다리지 않습니다. */
        void removeAll()
        {
            ScopedLock<mutex> lock{ _mutex };
            _inner.removeAll();
            _listEntry.clear(); // removeAll 이 안쪽 구독을 이미 무효로 만들었다. 푸는 일 없이 비운다
            detachAllSubscriptions();
            rebuildSnapshot();
        }

    protected:
        /** @brief 구독 @p id 가 풀렸습니다. 항목을 떼고, 떼기 전에 시작한 방송이 모두 끝나기를 기다립니다. */
        void releaseSubscription( uint64 id ) override
        {
            vector<shared_ptr<Snapshot>> listPending;
            {
                ScopedLock<mutex> lock{ _mutex };
                for ( size_t index = 0; index < _listEntry.size(); ++index )
                {
                    if ( _listEntry[index]._id != id )
                        continue;
                    _listEntry.erase( _listEntry.begin() + static_cast<ptrdiff_t>( index ) ); // 안쪽 구독의 소멸이 항목을 뺀다
                    break;
                }
                rebuildSnapshot();
                if ( isInBroadcastOnThisThread() == false ) // 이 출처를 방송 중인 스레드는 자기를 기다리게 되므로 기다리지 않는다
                    listPending = _listRetired;
            }
            if ( listPending.empty() )
                return;
            for ( const shared_ptr<Snapshot>& pSnapshot : listPending )
            {
                waitForBroadcasts( *pSnapshot );
            }
            listPending.clear();
            ScopedLock<mutex> lock{ _mutex };
            pruneRetired(); // 다 끝난 사본을 놓아 풀린 리스너의 사본(붙잡은 값)을 바로 지운다
        }

    private:
        /** @brief 방송이 볼 불변 사본을 다시 짓습니다. 아직 방송이 도는 옛 사본은 물러난 목록에 둡니다. 잠금을 쥐고 부릅니다. */
        void rebuildSnapshot() SW_REQUIRES_LOCK( _mutex )
        {
            pruneRetired();
            // 사본의 진행 수는 현재 사본일 때 잠금 안에서만 오른다. 여기서 0 이면 이 사본을 잡은 방송은 다시 생기지 않는다.
            if ( _pSnapshot != nullptr && _pSnapshot->_inFlight.load( std::memory_order_acquire ) > 0 )
                _listRetired.push_back( std::move( _pSnapshot ) );
            _pSnapshot.reset();
            const bool bBound = _inner.isBound();
            if ( bBound )
                _pSnapshot = sw::make_shared<Snapshot>( _inner );
            _bBound.store( bBound, std::memory_order_release );
        }

        /** @brief 물러난 사본 가운데 방송이 다 끝난 것을 놓습니다. 잠금을 쥐고 부릅니다. */
        void pruneRetired() SW_REQUIRES_LOCK( _mutex )
        {
            for ( size_t index = 0; index < _listRetired.size(); )
            {
                if ( _listRetired[index]->_inFlight.load( std::memory_order_acquire ) > 0 )
                {
                    ++index;
                    continue;
                }
                if ( index + 1 != _listRetired.size() )
                    _listRetired[index] = std::move( _listRetired.back() );
                _listRetired.pop_back();
            }
        }

        /** @brief 사본 @p snapshot 으로 도는 방송이 모두 끝날 때까지 기다립니다. */
        static void waitForBroadcasts( Snapshot& snapshot )
        {
            // 끝날 때까지 기다린다. 포기하고 돌아가면 해제한 리스너(그 객체)를 앞선 방송이 아직 부른다. 오래 걸리면 주기마다 알린다.
            uint32 waitedMs = 0;
            for ( ;; )
            {
                const uint32 inFlight = snapshot._inFlight.load( std::memory_order_acquire );
                if ( inFlight == 0 )
                    return;
                (void)Futex::waitFor( snapshot._inFlight, inFlight, kRetireWaitStepMs ); // 0 이 될 때만 깨우므로 한 번에 짧게 잔다
                waitedMs += kRetireWaitStepMs;
                if ( waitedMs >= kRetireWaitReportMs )
                {
                    SW_LOW_LEVEL_WARNING( "Still waiting for in-flight broadcasts after removing a listener - a listener may be blocked" );
                    waitedMs = 0;
                }
            }
        }

    private:
        mutable mutex                             _mutex;                  ///< 목록 · 사본을 지키는 잎 잠금(남의 코드를 부르는 동안 쥐지 않는다)
        multicast_type _inner                     SW_GUARDED_BY( _mutex ); ///< 등록 원본(사본을 짓는 데만 쓴다. 직접 방송하지 않는다)
        vector<Entry> _listEntry                  SW_GUARDED_BY( _mutex ); ///< 바깥 구독 번호 → 안쪽 구독
        IDAllocator<uint64> _idAllocator          SW_GUARDED_BY( _mutex ); ///< 바깥 구독 번호
        shared_ptr<Snapshot> _pSnapshot           SW_GUARDED_BY( _mutex ); ///< 방송이 잡는 현재 사본. 등록이 없으면 nullptr
        vector<shared_ptr<Snapshot>> _listRetired SW_GUARDED_BY( _mutex ); ///< 물러났지만 아직 방송이 도는 사본(해제가 이것을 모두 기다린다)
        atomic<bool>                              _bBound;                 ///< `isBound` — 잠금 없이 읽는다
    };
} // namespace sw
