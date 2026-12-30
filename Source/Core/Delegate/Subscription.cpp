/**
 * @file Subscription.cpp
 * @brief 구독의 제어 블록 — 잠금 · 목록 · 대상 포인터가 대상보다 오래 살고, 대상의 닫기가 진행 중인 해제를 기다립니다(감사 C-20).
 * @details 함수 몸통이 여기 있는 까닭: 해제 중 표시(스레드 지역 변수)가 프로세스에 하나여야 한다 — 헤더 인라인이면 모듈(DLL)마다 따로 생겨
 *          한 스레드가 게임 모듈에서 풀고 엔진에서 닫을 때 자기 해제를 못 알아보고 영영 기다린다.
 */
#include "pch.h"

#include "Core/Delegate/Subscription.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/vector.h"
#include "Core/Memory/MemoryBackend.h"

namespace sw
{
    /**
     * @class Subscription::Control
     * @brief 대상 하나의 구독 목록과 그 잠금을 든 제어 블록입니다. 구독이 하나도 없던 대상은 할당이 없습니다.
     * @details 참조 수 = 대상 1 + 블록을 가리키는 구독 수. 마지막 참조가 블록을 지운다. 정의는 이 파일에만 둔다(헤더가 spin_lock 을 끌어오지 않는다).
     *          블록과 목록 버퍼는 `Memory` 를 지나지 않고 `MemoryBackend` 에서 바로 잡는다. 할당 관찰자를 거는 일이 할당으로 그 관찰자를 부르지 않고, 프로세스 끝까지 걸린 등록
     *          (종료 누수 보고를 받는 쪽 자신)이 태그별 누수 검사에 새는 블록으로 잡히지 않는다.
     */
    class Subscription::Control final
    {
    public:
        /** @brief 이 스레드가 지금 안에 든 해제 함수 한 겹입니다(스택에 둔다). */
        struct ReleaseFrame
        {
            Control*            _pControl;
            const ReleaseFrame* _pOuter;
        };

        /** @brief `_releasingCount` 의 맨 위 비트 — 닫는 쪽이 기다리고 있다. 해제는 이 비트가 서 있을 때만 깨운다(평소 해제에 시스템 콜이 없다). */
        static constexpr uint32 kCloseWaiterBit = 1u << 31;

        static thread_local const ReleaseFrame*                t_pCurrentRelease;   ///< 이 스레드가 지금 안에 든 가장 안쪽 해제
        static thread_local const TargetBase::ScopedBroadcast* t_pCurrentBroadcast; ///< 이 스레드가 지금 안에 든 가장 안쪽 방송

        spin_lock                                                    _lock;                ///< 아래 `_pTarget` · 목록과 구독의 `_listIndex` · `_key` 를 지킨다
        TargetBase*                                                  _pTarget{ nullptr };  ///< 구독을 낸 대상. 끊기면 nullptr
        vector<Subscription*, MemoryBackendAllocator<Subscription*>> _listSubscription;    ///< 살아 있는 구독. 구독이 제 칸 번호(`_listIndex`)를 들어 빼기 · 옮기기가 상수 시간이다(차례는 지키지 않는다)
        atomic<uint32>                                               _refCount{ 1 };       ///< 대상 1 + 블록을 가리키는 구독 수. 0 이 되면 블록을 지운다
        atomic<uint32>                                               _activeCount{ 0 };    ///< 목록의 구독 수. 잠금 없이 묻는 쪽(`Target::hasSubscription`)이 읽는다
        atomic<uint32>                                               _releasingCount{ 0 }; ///< 해제 함수 안에 있는 구독 수. 맨 위 비트는 `kCloseWaiterBit`

        /** @brief @p pTarget 의 블록을 만듭니다. 참조 하나(대상의 것)를 든 채 돌려줍니다. */
        [[nodiscard]] static Control* create( TargetBase* pTarget ) noexcept;
        /**
         * @brief 닫힌 대상의 블록 칸 값입니다. 할당된 블록의 주소일 수 없다(정렬이 맞지 않는다) — LLVM `DenseMap` 의 tombstone 키와 같은 자리.
         * @details 닫힘을 따로 깃발로 두면 대상마다 8 B 가 는다.
         */
        [[nodiscard]] static Control* getClosed() noexcept { return reinterpret_cast<Control*>( uintptr_t{ 1 } ); }
        /** @brief 블록이 있고 대상이 닫히지 않았으면 true 입니다. */
        [[nodiscard]] static bool isOpen( const Control* pControl ) noexcept { return pControl != nullptr && pControl != getClosed(); }

        /** @brief 참조 하나를 놓습니다. 마지막 참조면 블록을 지웁니다. */
        void releaseReference() noexcept;
        /** @brief 열쇠 @p key 의 구독을 만들어 목록에 올립니다. */
        [[nodiscard]] Subscription makeLinkedSubscription( uint64 key ) noexcept;
        /** @brief @p subscription 이 목록에 올라 있으면 true 입니다. 잠금을 쥐고 부릅니다. */
        [[nodiscard]] bool isLinkedLocked( const Subscription& subscription ) const noexcept SW_REQUIRES_LOCK( _lock );
        /** @brief @p subscription 을 목록에서 빼고 열쇠를 지웁니다. 잠금을 쥐고 부릅니다. */
        void unlinkLocked( Subscription& subscription ) noexcept SW_REQUIRES_LOCK( _lock );
        /** @brief 목록의 구독을 모두 무효화합니다(해제 함수는 부르지 않는다). 잠금을 쥐고 부릅니다. */
        void unlinkAllLocked() noexcept SW_REQUIRES_LOCK( _lock );
        /** @brief 대상과 끊습니다 — 구독을 모두 무효화하고, 이 뒤로 어느 구독도 해제를 시작하지 않습니다. */
        void disconnect() noexcept;
        /** @brief 이 블록의 해제가 다른 스레드에서 끝날 때까지 기다립니다. 이 스레드가 안에 든 해제는 기다리지 않습니다(자기를 기다리게 된다). */
        void waitForReleases() noexcept;
    };

    thread_local const Subscription::Control::ReleaseFrame*       Subscription::Control::t_pCurrentRelease{ nullptr };
    thread_local const Subscription::TargetBase::ScopedBroadcast* Subscription::Control::t_pCurrentBroadcast{ nullptr };

    // ------------------------------------------------------------------------------
    // Subscription::Control
    // ------------------------------------------------------------------------------
    Subscription::Control* Subscription::Control::create( TargetBase* pTarget ) noexcept
    {
        static_assert( alignof( Control ) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__ );
        void* const pBlock = MemoryBackend::allocate( sizeof( Control ) );
        if ( pBlock == nullptr )
            SW_LOW_LEVEL_FATAL( "out of memory while making a subscription" );
        Control* const pControl = ::new ( pBlock ) Control;
        pControl->_pTarget      = pTarget;
        return pControl;
    }

    void Subscription::Control::releaseReference() noexcept
    {
        if ( _refCount.fetch_sub( 1, std::memory_order_acq_rel ) != 1 )
            return;
        this->~Control();
        MemoryBackend::free( this );
    }

    Subscription Subscription::Control::makeLinkedSubscription( uint64 key ) noexcept
    {
        _refCount.fetch_add( 1, std::memory_order_relaxed );
        Subscription subscription;
        subscription._pControl = this;
        subscription._key      = key;
        {
            scoped_lock<spin_lock> lock{ _lock };
            subscription._listIndex = static_cast<uint32>( _listSubscription.size() );
            _listSubscription.push_back( &subscription );
            _activeCount.fetch_add( 1, std::memory_order_release );
        }
        // 반환이 옮기면(NRVO 가 아니면) 이동 생성자가 목록의 칸을 새 객체로 고친다.
        return subscription;
    }

    bool Subscription::Control::isLinkedLocked( const Subscription& subscription ) const noexcept
    {
        return subscription._listIndex != constant::InvalidIndex::kUint32;
    }

    void Subscription::Control::unlinkLocked( Subscription& subscription ) noexcept
    {
        VectorUtil::removeAtSwapTracked( _listSubscription, subscription, &Subscription::_listIndex, constant::InvalidIndex::kUint32 );
        subscription._key = 0;
        _activeCount.fetch_sub( 1, std::memory_order_release );
    }

    void Subscription::Control::unlinkAllLocked() noexcept
    {
        for ( Subscription* const pSubscription : _listSubscription )
        {
            pSubscription->_key       = 0;
            pSubscription->_listIndex = constant::InvalidIndex::kUint32;
        }
        _listSubscription.clear();
        _activeCount.store( 0, std::memory_order_release );
    }

    void Subscription::Control::disconnect() noexcept
    {
        scoped_lock<spin_lock> lock{ _lock };
        _pTarget = nullptr;
        unlinkAllLocked();
    }

    void Subscription::Control::waitForReleases() noexcept
    {
        uint32 ownReleaseCount = 0;
        for ( const ReleaseFrame* pFrame = t_pCurrentRelease; pFrame != nullptr; pFrame = pFrame->_pOuter )
        {
            if ( pFrame->_pControl == this )
                ++ownReleaseCount;
        }
        if ( ( _releasingCount.load( std::memory_order_acquire ) & ~kCloseWaiterBit ) <= ownReleaseCount )
            return;
        // 끝까지 기다린다 — 포기하면 해제가 소멸된 주인을 만진다. 표시를 먼저 세우고 수를 다시 보므로 깨움을 놓치지 않는다(Futex 는 값이 그대로일 때만 잔다).
        (void)_releasingCount.fetch_or( kCloseWaiterBit, std::memory_order_acq_rel );
        for ( ;; )
        {
            const uint32 releasingCount = _releasingCount.load( std::memory_order_acquire );
            if ( ( releasingCount & ~kCloseWaiterBit ) <= ownReleaseCount )
                return;
            Futex::wait( _releasingCount, releasingCount );
        }
    }

    // ------------------------------------------------------------------------------
    // Subscription
    // ------------------------------------------------------------------------------
    void Subscription::reset() noexcept
    {
        Control* const pControl = _pControl;
        if ( pControl == nullptr )
            return;
        _pControl = nullptr;

        void*                          pOwner{ nullptr };
        TargetBase::RawReleaseFunction pfnRelease{ nullptr };
        uint64                         key{ 0 };
        {
            scoped_lock<spin_lock> lock{ pControl->_lock };
            if ( pControl->isLinkedLocked( *this ) )
            {
                key        = _key;
                pOwner     = pControl->_pTarget->_pOwner; // 목록에 있으면 대상은 열려 있다(닫기가 목록을 비운다)
                pfnRelease = pControl->_pTarget->_pfnRelease;
                pControl->unlinkLocked( *this );
                // 잠금 안에서 올린다 — 뒤에 잠금을 잡는 닫기가 이 수를 반드시 본다
                if ( pfnRelease != nullptr )
                    pControl->_releasingCount.fetch_add( 1, std::memory_order_relaxed );
            }
        }
        if ( pfnRelease != nullptr )
        {
            const Control::ReleaseFrame frame{ pControl, Control::t_pCurrentRelease };
            Control::t_pCurrentRelease = &frame;
            pfnRelease( pOwner, key );
            Control::t_pCurrentRelease = frame._pOuter;
            // 해제가 끝났다 — 이 뒤로 대상을 만지지 않는다. 블록은 이 구독의 참조가 살려 둔다.
            const uint32 previousCount = pControl->_releasingCount.fetch_sub( 1, std::memory_order_acq_rel );
            if ( ( previousCount & Control::kCloseWaiterBit ) != 0 )
                Futex::wakeAll( pControl->_releasingCount );
        }
        pControl->releaseReference();
    }

    bool Subscription::isActive() const noexcept
    {
        Control* const pControl = _pControl;
        if ( pControl == nullptr )
            return false;
        scoped_lock<spin_lock> lock{ pControl->_lock };
        return pControl->isLinkedLocked( *this );
    }

    void Subscription::takeFrom( Subscription& other ) noexcept
    {
        Control* const pControl = other._pControl;
        if ( pControl == nullptr )
            return;
        scoped_lock<spin_lock> lock{ pControl->_lock };
        _pControl       = pControl; // 블록 참조가 그대로 옮겨 온다
        other._pControl = nullptr;
        if ( pControl->isLinkedLocked( other ) )
        {
            _key                                    = other._key;
            _listIndex                              = std::exchange( other._listIndex, constant::InvalidIndex::kUint32 );
            pControl->_listSubscription[_listIndex] = this;
        }
        other._key = 0;
    }

    // ------------------------------------------------------------------------------
    // Subscription::TargetBase
    // ------------------------------------------------------------------------------
    Subscription::TargetBase::ScopedBroadcast::ScopedBroadcast( const TargetBase& target ) noexcept
        : _pTarget{ &target }
        , _pOuter{ Control::t_pCurrentBroadcast }
    {
        Control::t_pCurrentBroadcast = this;
    }

    Subscription::TargetBase::ScopedBroadcast::~ScopedBroadcast()
    {
        Control::t_pCurrentBroadcast = _pOuter;
    }

    bool Subscription::TargetBase::isInBroadcastOnThisThread() const noexcept
    {
        for ( const ScopedBroadcast* pScope = Control::t_pCurrentBroadcast; pScope != nullptr; pScope = pScope->_pOuter )
        {
            if ( pScope->_pTarget == this )
                return true;
        }
        return false;
    }

    // ---- 여럿을 받는 대상 ----
    Subscription Subscription::TargetBase::makeSubscriptionOf( uint64 key ) noexcept
    {
        Control* pControl = _pControl.load( std::memory_order_acquire );
        if ( pControl == nullptr )
        {
            // 여러 스레드 대상(로그 리스너)은 첫 구독을 동시에 낼 수 있다 — 먼저 건 블록이 이기고 진 쪽은 제 블록을 지운다.
            Control* const pCreated = Control::create( this );
            if ( _pControl.compare_exchange_strong( pControl, pCreated, std::memory_order_acq_rel, std::memory_order_acquire ) )
                pControl = pCreated;
            else
                pCreated->releaseReference();
        }
        SW_LOW_LEVEL_ASSERT( pControl != Control::getClosed(), "makeSubscription on a closed Subscription::Target" );
        return pControl->makeLinkedSubscription( key );
    }

    uint64 Subscription::TargetBase::findKeyOf( const Subscription& subscription ) const noexcept
    {
        Control* const pControl = _pControl.load( std::memory_order_acquire );
        if ( Control::isOpen( pControl ) == false || subscription._pControl != pControl )
            return 0;
        scoped_lock<spin_lock> lock{ pControl->_lock };
        return pControl->isLinkedLocked( subscription ) ? subscription._key : 0;
    }

    bool Subscription::TargetBase::hasActiveSubscriptions() const noexcept
    {
        const Control* const pControl = _pControl.load( std::memory_order_acquire );
        return Control::isOpen( pControl ) && pControl->_activeCount.load( std::memory_order_acquire ) != 0;
    }

    void Subscription::TargetBase::detachKey( uint64 key ) noexcept
    {
        Control* const pControl = _pControl.load( std::memory_order_acquire );
        if ( Control::isOpen( pControl ) == false )
            return;
        scoped_lock<spin_lock> lock{ pControl->_lock };
        const optional<size_t> foundIndex = VectorUtil::findLastIndexIf( pControl->_listSubscription, [key]( const Subscription* pSubscription )
        { return pSubscription->_key == key; } );
        if ( foundIndex.has_value() )
            pControl->unlinkLocked( *pControl->_listSubscription[*foundIndex] );
    }

    void Subscription::TargetBase::detachAllKeys() noexcept
    {
        Control* const pControl = _pControl.load( std::memory_order_acquire );
        if ( Control::isOpen( pControl ) == false )
            return;
        scoped_lock<spin_lock> lock{ pControl->_lock };
        pControl->unlinkAllLocked();
    }

    void Subscription::TargetBase::takeControlFrom( TargetBase& other ) noexcept
    {
        SW_LOW_LEVEL_ASSERT( this != &other, "Subscription::Target cannot take its own subscriptions" );
        // 옮기는 대상은 한 스레드 형식뿐이라 두 칸을 다투는 쪽이 없다
        Control* const pTaken = other._pControl.exchange( nullptr, std::memory_order_acq_rel );
        Control* const pOld   = _pControl.exchange( pTaken, std::memory_order_acq_rel );
        if ( pTaken != nullptr )
        {
            scoped_lock<spin_lock> lock{ pTaken->_lock };
            pTaken->_pTarget = this;
        }
        if ( pOld != nullptr )
        {
            pOld->disconnect();
            pOld->releaseReference();
        }
    }

    // ---- 하나만 받는 대상 ----
    Subscription Subscription::TargetBase::tryOccupy( uint64 key ) noexcept
    {
        if ( _pControl.load( std::memory_order_acquire ) != nullptr )
            return {};
        // 구독을 목록에 올린 뒤에 내건다 — 내건 순간부터 다른 스레드가 갈아 끼우거나 닫으며 그 구독을 무효화할 수 있어야 한다.
        Control* const pCreated     = Control::create( this );
        Subscription   subscription = pCreated->makeLinkedSubscription( key );
        Control*       pExpected{ nullptr };
        if ( _pControl.compare_exchange_strong( pExpected, pCreated, std::memory_order_acq_rel, std::memory_order_acquire ) == false )
        {
            pCreated->disconnect();
            pCreated->releaseReference();
        }
        return subscription;
    }

    Subscription Subscription::TargetBase::occupy( uint64 key ) noexcept
    {
        Control* const pCreated     = Control::create( this );
        Subscription   subscription = pCreated->makeLinkedSubscription( key );
        Control* const pOld         = _pControl.exchange( pCreated, std::memory_order_acq_rel );
        SW_LOW_LEVEL_ASSERT( pOld != Control::getClosed(), "rebind on a closed Subscription::Target" );
        if ( pOld != nullptr )
        {
            // 앞 구독의 해제가 다른 스레드에서 돌고 있으면 끝나기를 기다린다 — 같은 항목을 다시 걸 때 그 해제가 새로 건 항목을 비우지 않는다.
            pOld->disconnect();
            pOld->waitForReleases();
            pOld->releaseReference();
        }
        return subscription;
    }

    void Subscription::TargetBase::releaseOccupant() noexcept
    {
        Control* const pReleasing = Control::t_pCurrentRelease->_pControl;
        Control*       pExpected  = pReleasing;
        if ( _pControl.compare_exchange_strong( pExpected, nullptr, std::memory_order_acq_rel, std::memory_order_relaxed ) )
            pReleasing->releaseReference(); // 대상의 참조. 블록은 풀리는 구독의 참조가 살려 둔다
    }

    Subscription::Control* Subscription::TargetBase::suspendOccupant() noexcept
    {
        return _pControl.exchange( nullptr, std::memory_order_acq_rel );
    }

    bool Subscription::TargetBase::resumeOccupant( Control* pControl ) noexcept
    {
        SW_LOW_LEVEL_ASSERT( _pControl.load( std::memory_order_acquire ) == nullptr, "release the test's own subscription before the suspended item is restored" );
        if ( pControl == nullptr )
            return false;
        if ( pControl->_activeCount.load( std::memory_order_acquire ) == 0 )
        {
            pControl->releaseReference();
            return false;
        }
        _pControl.store( pControl, std::memory_order_release );
        return true;
    }

    void Subscription::TargetBase::close() noexcept
    {
        Control* const pControl = _pControl.exchange( Control::getClosed(), std::memory_order_acq_rel );
        if ( Control::isOpen( pControl ) == false )
            return;
        pControl->disconnect();
        pControl->waitForReleases();
        pControl->releaseReference();
    }
} // namespace sw
