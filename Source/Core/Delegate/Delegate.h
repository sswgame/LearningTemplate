/**
 * @file Delegate.h
 * @brief 타입 안전 델리게이트 · 멀티캐스트 델리게이트 · 핸들입니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/array.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) 전방 선언 — 실제 구현은 아래 두 템플릿의 시그니처별 특수화에 있다
    // ------------------------------------------------------------------------------
    /** @brief 대상 하나를 붙이는 콜백입니다(함수 · 멤버 함수 · 람다). */
    template <typename T>
    class Delegate;
    /**
     * @brief 여러 Delegate 를 모아 한꺼번에 호출(broadcast)합니다.
     * @tparam TLock `void` 면 한 스레드 안의 알림(아래), `mutex` 면 여러 스레드가 등록 · 해제 · 방송하는 알림(아래 4)입니다.
     */
    template <typename Signature, typename TLock = void>
    class MulticastDelegate;

    // ------------------------------------------------------------------------------
    // 2) Delegate — create / operator() / isBound. 람다는 인라인 버퍼에만 둔다(힙 없음)
    // ------------------------------------------------------------------------------
    /** @brief 호출할 대상을 하나 붙입니다. */
    template <typename R, typename... Args>
    class Delegate<R( Args... )>
    {
    public:
        /** @brief 람다 저장소의 복사 · 이동 · 파괴 연산 종류입니다. */
        enum class DelegateManagerOp
        {
            Copy,
            Move,
            Destroy,
        };

        using manager_function = void* ( * )( DelegateManagerOp, void*, const void* );
        /** @brief 델리게이트 하나의 크기 상한입니다(캐시 줄 하나). 틱 뒤 큐 · 멀티캐스트 항목이 델리게이트를 값으로 든다. */
        static constexpr size_t kObjectSize = 64;
        /**
         * @brief 람다를 힙 없이 담는 자리의 크기입니다. 상한에서 포인터 셋(대상 · 호출 · 관리 함수)을 뺀 나머지 전부다 — 64 비트에서 40 B(포인터 다섯, `this` + 글 하나 + 값 하나).
         * @details MSVC `std::function` 은 함수 객체를 약 48 B 까지 제자리에 두지만 객체가 64 B 다. 버퍼를 맨 앞에 둬 정렬 패딩 없이 상한을 다 쓴다.
         *          넘는 람다는 컴파일되지 않는다(`create` 의 `static_assert`). 검사 구성은 `string` · `vector` 가 48 B · 64 B 라 값으로 담지 못한다 —
         *          상태는 주인 객체(또는 호출 동안 사는 객체)의 구조체 하나에 두고 `SW_DELEGATE_METHOD` 로 붙인다. 언리얼 `TDelegate` 는 넘는 람다를 힙에 두지만
         *          호출처마다 할당이 숨어 프레임 할당 수가 흔들렸다.
         */
        static constexpr size_t kInlineBufferSize = kObjectSize - 3 * sizeof( void* );

        /** @brief 람다를 인라인 버퍼에 담을 수 있는지입니다. 이동이 예외를 던지면 버퍼 안에 둘 수 없다(`moveFrom` 이 noexcept). 거짓이면 `create` 가 컴파일되지 않는다. */
        template <typename Lambda>
        static constexpr bool kStoresInline = sizeof( Lambda ) <= kInlineBufferSize && alignof( Lambda ) <= alignof( std::max_align_t ) && std::is_nothrow_move_constructible_v<Lambda>;

        /** @brief 컴파일 타임 함수 포인터로 바인딩합니다. */
        template <auto Function, typename = std::enable_if_t<std::is_invocable_r_v<R, decltype( Function ), Args...>>>
        static Delegate create()
        {
            Delegate newDelegate{};
            newDelegate._pInstance = nullptr;
            newDelegate._stubFunc  = static_cast<stub_function>( []( const void*, Args... args ) -> R
            { return std::invoke( Function, std::forward<Args>( args )... ); } );

            return newDelegate;
        }

        /** @brief const 인스턴스의 멤버 함수를 바인딩합니다. */
        template <auto MemberFunction, typename Class, typename = std::enable_if_t<std::is_invocable_r_v<R, decltype( MemberFunction ), const Class*, Args...>>>
        static Delegate create( const Class* pClassInstance )
        {
            Delegate newDelegate{};
            newDelegate._pInstance = pClassInstance;
            newDelegate._stubFunc  = static_cast<stub_function>( []( const void* pPointer, Args... args ) -> R
            {
                const Class* pInstance = static_cast<const Class*>( pPointer );
                return std::invoke( MemberFunction, pInstance, std::forward<Args>( args )... );
            } );

            return newDelegate;
        }

        /** @brief 인스턴스의 멤버 함수를 바인딩합니다. */
        template <auto MemberFunction, typename Class, typename = std::enable_if_t<std::is_invocable_r_v<R, decltype( MemberFunction ), Class*, Args...>>>
        static Delegate create( Class* pClassInstance )
        {
            Delegate newDelegate{};
            newDelegate._pInstance = pClassInstance;
            newDelegate._stubFunc  = static_cast<stub_function>( []( const void* pPointer, Args... args ) -> R
            {
                Class* pInstance = const_cast<Class*>( static_cast<const Class*>( pPointer ) );
                return std::invoke( MemberFunction, pInstance, std::forward<Args>( args )... );
            } );

            return newDelegate;
        }

        /**
         * @brief 람다로 델리게이트를 만듭니다.
         * @note 자주 불리는 이벤트(예: 매 프레임 발생하는 Tick)에는 람다 대신 멤버 함수 바인딩(SW_DELEGATE_METHOD)을 쓰십시오.
         */
        template <typename Lambda, typename = std::enable_if_t<std::is_same_v<std::decay_t<Lambda>, Delegate> == false && std::is_invocable_r_v<R, Lambda, Args...>>>
        Delegate( const Lambda& lambdaFunc ) { *this = create( lambdaFunc ); } // NOLINT(misc-explicit-constructor): 콜백 자리에 람다를 그대로 넘긴다(std::function)

        /** @brief 빈 델리게이트를 만듭니다. */
        Delegate() = default;

        /** @brief nullptr 로 빈 델리게이트를 만듭니다. */
        Delegate( std::nullptr_t ) {} // NOLINT(misc-explicit-constructor): 콜백 자리에 nullptr 를 그대로 넘긴다(std::function)

        /** @brief 바인딩과 람다 저장소를 해제합니다. */
        ~Delegate() { release(); }

        /** @brief 대상과 람다 저장소를 복제합니다. */
        Delegate( const Delegate& other ) { copyFrom( other ); }

        /** @brief 대상과 람다 저장소를 넘겨받습니다. */
        Delegate( Delegate&& other ) noexcept { moveFrom( std::move( other ) ); }

        /** @brief 복사 대입합니다. */
        // 자기 대입은 `this != &other` 로 막는다. release() 가 먼저 돌기 때문에 이 가드가 없으면 자기 저장소를 해제한 뒤
        // 읽게 된다. copy-and-swap 이 아니라서 검사기가 짚지만, 이 경우엔 가드가 맞다.
        // NOLINTNEXTLINE(bugprone-unhandled-self-assignment)
        Delegate& operator=( const Delegate& other )
        {
            if ( this != &other )
            {
                release();
                copyFrom( other );
            }
            return *this;
        }

        /** @brief 이동 대입합니다. */
        Delegate& operator=( Delegate&& other ) noexcept
        {
            if ( this != &other )
            {
                release();
                moveFrom( std::move( other ) );
            }
            return *this;
        }

        /** @brief 정적 함수 포인터로 델리게이트를 만듭니다. */
        Delegate( R ( *func )( Args... ) ) { *this = create( func ); } // NOLINT(misc-explicit-constructor): 콜백 자리에 함수를 그대로 넘긴다(std::function)

        /**
         * @brief 두 델리게이트가 같은 대상을 가리키는지 비교합니다.
         * @note 람다로 만든 Delegate 는 복사하면 서로 다른 인스턴스로 취급되어 항상 false 입니다. MulticastDelegate 의 항목은 대상이 아니라
         *       `add` 가 돌려준 구독(`Subscription`)으로만 뗍니다.
         */
        bool operator==( const Delegate& other ) const
        {
            if ( _stubFunc != other._stubFunc )
                return false;
            if ( _managerFunc != other._managerFunc )
                return false;
            return _pInstance == other._pInstance;
        }

        /** @brief 다른지 비교합니다. */
        bool operator!=( const Delegate& other ) const { return ( *this == other ) == false; }
        /** @brief 바인딩이 없으면 true 입니다. */
        bool operator==( std::nullptr_t ) const { return _stubFunc == nullptr; }
        /** @brief 바인딩이 있으면 true 입니다. */
        bool operator!=( std::nullptr_t ) const { return _stubFunc != nullptr; }

        /** @brief 호출할 수 있는 상태(바인딩됨)인지 확인합니다. */
        bool isBound() const { return _stubFunc != nullptr; }

        /** @brief 바인딩된 대상을 호출합니다. 비어 있으면 assert 합니다. */
        template <typename... UArgs, typename = std::enable_if_t<std::is_invocable_v<R( Args... ), UArgs...>>>
        R operator()( UArgs&&... args ) const
        {
            SW_ASSERT( isBound() );
            return std::invoke( _stubFunc, _pInstance, std::forward<UArgs>( args )... );
        }

        /** @brief 런타임 함수 포인터로 델리게이트를 만듭니다. */
        static Delegate create( R ( *pFunc )( Args... ) )
        {
            Delegate newDelegate{};
            newDelegate._pInstance = reinterpret_cast<const void*>( pFunc );
            newDelegate._stubFunc  = static_cast<stub_function>( []( const void* pPointer, Args... args ) -> R
            {
                R ( *pFn )( Args... ) = reinterpret_cast<R ( * )( Args... )>( const_cast<void*>( pPointer ) );
                return pFn( std::forward<Args>( args )... );
            } );

            return newDelegate;
        }

        /**
         * @brief 람다나 함수 객체로 델리게이트를 만듭니다.
         * @note 매 프레임 불리는 Tick 처럼 아주 자주 불리는 콜백에는 람다 대신 멤버 함수 바인딩(SW_DELEGATE_METHOD)을 쓰십시오.
         */
        template <typename Lambda>
        static Delegate create( const Lambda& lambdaFunc )
        {
            static_assert( sizeof( Lambda ) <= kInlineBufferSize, "람다 캡처가 델리게이트 인라인 버퍼(kInlineBufferSize)를 넘는다. 상태를 구조체 하나에 모아 SW_DELEGATE_METHOD 로 붙이거나, 그 자리에서 부르고 끝나는 콜백이면 템플릿 인자로 받는다" );
            static_assert( alignof( Lambda ) <= alignof( std::max_align_t ), "람다 캡처의 정렬이 max_align_t 보다 커 인라인 버퍼에 담지 못한다" );
            static_assert( std::is_nothrow_move_constructible_v<Lambda>, "람다 캡처의 이동이 noexcept 가 아니라 인라인 버퍼에 담지 못한다(델리게이트 이동은 noexcept)" );

            Delegate newDelegate{};
            newDelegate._managerFunc = &lambdaManager<Lambda>;
            // NOLINTNEXTLINE(performance-unnecessary-value-param): 스텁의 서명은 `stub_function`(`R ( * )( const void*, Args... )`) 그대로여야 한다
            newDelegate._stubFunc = static_cast<stub_function>( []( const void* pPointer, Args... args ) -> R
            {
                const Lambda* pInstance = static_cast<const Lambda*>( pPointer );
                return const_cast<Lambda*>( pInstance )->operator()( std::forward<Args>( args )... );
            } );
            sw_placement_new( &newDelegate._inlineBuffer ) Lambda( lambdaFunc );
            newDelegate._pInstance = &newDelegate._inlineBuffer;
            // NOLINTNEXTLINE(clang-analyzer-core.StackAddressEscape): 돌려줄 때 이동 생성자(`moveFrom`)가 `_pInstance` 를 받는 쪽 버퍼로 다시 맞춘다(NRVO 면 같은 객체다)
            return newDelegate;
        }

    private:
        using stub_function = R ( * )( const void*, Args... );

        /** @brief 바인딩을 해제합니다. */
        void release()
        {
            if ( _managerFunc )
                _managerFunc( DelegateManagerOp::Destroy, &_inlineBuffer, nullptr );
            _pInstance   = nullptr;
            _stubFunc    = nullptr;
            _managerFunc = nullptr;
        }

        /** @brief 다른 델리게이트의 바인딩을 가져옵니다. 람다 저장소는 관리 함수가 @p managerOp(Copy · Move)로 다룹니다. */
        void bindFrom( const Delegate& other, const DelegateManagerOp managerOp )
        {
            _stubFunc    = other._stubFunc;
            _managerFunc = other._managerFunc;
            if ( _managerFunc )
                _pInstance = _managerFunc( managerOp, &_inlineBuffer, &other._inlineBuffer );
            else
                _pInstance = other._pInstance;
        }

        /** @brief 다른 델리게이트를 복사해 옵니다. */
        void copyFrom( const Delegate& other ) { bindFrom( other, DelegateManagerOp::Copy ); }

        /** @brief 다른 델리게이트를 옮겨 옵니다. */
        void moveFrom( Delegate&& other ) // NOLINT(cppcoreguidelines-rvalue-reference-param-not-moved): 이 함수가 이동의 구현이다 — 칸을 넘겨받고 원본을 비운다
        {
            bindFrom( other, DelegateManagerOp::Move );
            other._pInstance   = nullptr;
            other._stubFunc    = nullptr;
            other._managerFunc = nullptr;
        }

        /** @brief 람다 저장소를 복사 · 이동 · 파괴합니다. */
        template <typename Lambda>
        static void* lambdaManager( DelegateManagerOp managerOp, void* pDestination, const void* pSrc )
        {
            switch ( managerOp )
            {
                case DelegateManagerOp::Copy:
                {
                    sw_placement_new( pDestination ) Lambda( *static_cast<const Lambda*>( pSrc ) );
                    return pDestination;
                }
                case DelegateManagerOp::Move:
                {
                    Lambda* pSource = static_cast<Lambda*>( const_cast<void*>( pSrc ) );
                    sw_placement_new( pDestination ) Lambda( std::move( *pSource ) );
                    // 옮긴 뒤 원래 자리를 파괴한다. `moveFrom` 이 원본의 관리자를 지우므로 그 뒤로는 아무도 원본을 파괴하지 않는다. 이 줄이
                    // 없으면 이동이 사실상 복사인 캡처(복사 생성자만 둔 참조 카운트 핸들 등)는 참조가 새고 소멸자의 부작용이 사라진다.
                    pSource->~Lambda();
                    return pDestination;
                }
                case DelegateManagerOp::Destroy:
                {
                    static_cast<Lambda*>( pDestination )->~Lambda();
                    return nullptr;
                }
            }
            return nullptr;
        }

    private:
        // 버퍼가 맨 앞이다 — 포인터 셋 뒤에 두면 `max_align_t` 가 16 인 곳(Clang · GCC)에서 버퍼 앞에 패딩 8 B 가 생겨 상한을 넘는다.
        alignas( std::max_align_t ) uint8 _inlineBuffer[kInlineBufferSize]{}; ///< 람다 자리라 크기가 계약이다 — 레이스 칸이 붙는 sw::array 대신 C 배열
        const void*      _pInstance{ nullptr };
        stub_function    _stubFunc{ nullptr };
        manager_function _managerFunc{ nullptr };
    };

    /** @brief 배포에 없는 개발 대리자(`Delegate<build::PresentInDev<R( Args... )>>`)입니다. 저장이 없고 `isBound` 가 컴파일 때 false 라 부르는 갈래가 사라진다(`build::AbsentInShipping`). */
    template <typename R, typename... Args>
    class Delegate<build::AbsentInShipping<R( Args... )>>
    {
    public:
        [[nodiscard]] static constexpr bool isBound() noexcept { return false; }
        R                                   operator()( Args... ) const { return R(); }
    };

    // 칸이 늘면 버퍼(`kInlineBufferSize`)를 다시 정한다 — 상한을 넘기면 델리게이트를 값으로 든 큐마다 캐시 줄이 둘이 된다.
    static_assert( sizeof( Delegate<void()> ) == Delegate<void()>::kObjectSize, "Delegate must fill exactly one cache line (buffer + three pointers)" );

    // ------------------------------------------------------------------------------
    // 3) MulticastDelegate — add(구독) / broadcast. 구독이 풀리는 것은 broadcast 가 끝난 뒤로 미룬다.
    //    구독 번호는 인스턴스 안에서만 겹치지 않으면 된다. 구독은 자기를 낸 대상에만 풀리므로(`Subscription`) 다른 델리게이트의 번호와 섞일 길이 없다.
    // ------------------------------------------------------------------------------
    /**
     * @class MulticastDelegate
     * @brief 여러 델리게이트를 모아 두고 한꺼번에 호출하는 컨테이너입니다.
     * @details 등록은 `add` 가 돌려주는 `Subscription` 이 소유합니다. 구독이 사라지면 항목이 빠지고, 이 객체가 먼저 사라지면 구독이 무효가 됩니다.
     *          복사본은 항목을 가져가지만 구독은 원본에 남습니다(`broadcastSnapshot` 용 사본). 이동은 구독도 데려갑니다.
     */
    template <typename R, typename... Args>
    class MulticastDelegate<R( Args... ), void>
    {
        using delegate_type = Delegate<R( Args... )>;

        /** @brief 구독 하나입니다. 번호 0 은 푼 항목입니다. */
        struct DelegateEntry
        {
            uint64        _id;
            MemoryTag     _memoryTag; ///< 구독한 때의 할당 태그. 부르는 동안 건다(`Memory::resolveSubscriberMemoryTag`)
            delegate_type _delegate;
        };

    public:
        /** @brief 빈 구독 리스트로 둡니다. */
        MulticastDelegate() noexcept
            : _listDelegate{}
            , _listPendingAdd{}
            , _lastID{ 0 }
            , _removedCount{ 0 }
            , _broadcastDepth{ 0 }
        {
        }
        ~MulticastDelegate() = default;

        // ------------------------------------------------------------------------------
        // 복사 · 이동 — broadcast 상태는 값의 일부가 아니다
        //
        // 이 넷을 직접 정의하는 이유는 두 가지다.
        //
        // 1) 이동이 복사로 대체되지 않게. 복사 생성자를 `= default` 로 *선언*하는 순간 암시적 이동 생성자와 이동
        //    대입이 만들어지지 않는다(C++ 규칙). 그러면 `MulticastDelegate` 를 옮길 때마다 구독자 벡터가 통째로 깊은
        //    복사되고(`is_nothrow_move_constructible` 이 false), `std::move` 한 뒤에도 원본이 그대로 남는다.
        // 2) `_broadcastDepth` 와 broadcast 중에 미룬 일(푼 항목 표시 · 더할 항목)은 그 인스턴스의 호출 스택 상태다.
        //    사본은 깊이 0 에서 시작하고 미룬 일은 반영한 모양(푼 항목은 빼고 더할 항목은 붙인 목록)으로 받는다.
        //
        // 대입은 받는 쪽의 깊이를 건드리지 않는다(그 깊이는 지금 이 객체를 broadcast 중인 호출 스택의 것이다). broadcast 중의 대입은
        // 지금 항목을 모두 푼 것으로 표시하고 새 항목을 더할 목록에 둔다. 순회가 부르고 있는 델리게이트를 그 자리에서 파괴하지 않기 위해서다.
        // 구독(`Subscription`)은 복사가 데려가지 않고 이동이 데려간다(`Subscription::Target::takeSubscriptionsFrom`). 대입은 교체되는 항목의 구독을 무효화한다.
        // 구독 번호(`_lastID`)는 항목과 함께 따라간다. 받은 항목의 번호와 이 객체가 다음에 낼 번호가 겹치면 구독 하나를 풀 때 다른 항목이 빠진다.
        // ------------------------------------------------------------------------------
        /** @brief 구독 리스트만 복제합니다. broadcast 상태와 구독은 가져오지 않습니다. */
        MulticastDelegate( const MulticastDelegate& other )
            : _listDelegate{ other.copyLiveEntries() }
            , _listPendingAdd{}
            , _lastID{ other._lastID }
            , _removedCount{ 0 }
            , _broadcastDepth{ 0 }
        {
        }

        /** @brief 구독 리스트를 넘겨받습니다. 원본은 빈 상태로 남습니다. */
        MulticastDelegate( MulticastDelegate&& other ) noexcept
            : _listDelegate{ other.takeLiveEntries() }
            , _listPendingAdd{}
            , _lastID{ other._lastID }
            , _removedCount{ 0 }
            , _broadcastDepth{ 0 }
        {
            _subscriptionTarget.takeSubscriptionsFrom( other._subscriptionTarget );
        }

        /** @brief 구독 리스트만 대입합니다. 이 객체의 broadcast 깊이는 그대로 둡니다. */
        MulticastDelegate& operator=( const MulticastDelegate& other )
        {
            if ( this != &other )
            {
                _subscriptionTarget.detachAll();
                replaceEntries( other.copyLiveEntries() );
                _lastID = other._lastID; // 옛 구독은 위에서 풀었고 옛 항목은 지웠거나 푼 표시(0)다
            }
            return *this;
        }

        /** @brief 구독 리스트를 넘겨받습니다. 이 객체의 broadcast 깊이는 그대로 둡니다. */
        MulticastDelegate& operator=( MulticastDelegate&& other ) noexcept
        {
            if ( this != &other )
            {
                _subscriptionTarget.takeSubscriptionsFrom( other._subscriptionTarget );
                replaceEntries( other.takeLiveEntries() );
                _lastID = other._lastID;
            }
            return *this;
        }

        /** @brief 두 멀티캐스트 델리게이트가 같은 대상 목록을 가졌는지 비교합니다. */
        bool operator==( const MulticastDelegate& other ) const
        {
            if ( _listDelegate.size() != other._listDelegate.size() )
                return false;

            const uint32 delegateCount = static_cast<uint32>( _listDelegate.size() );
            for ( uint32 delegateIndex = 0; delegateIndex < delegateCount; ++delegateIndex )
            {
                if ( _listDelegate[delegateIndex]._delegate != other._listDelegate[delegateIndex]._delegate )
                    return false;
            }
            return true;
        }

        /** @brief 다른지 비교합니다. */
        bool operator!=( const MulticastDelegate& other ) const { return ( *this == other ) == false; }

        /** @brief 등록된 델리게이트가 하나라도 있는지 확인합니다. */
        bool isBound() const { return _listDelegate.empty() == false; }
        /** @brief 등록된 델리게이트 수입니다(broadcast 중에 푼 것은 끝날 때까지 세고, 더한 것은 끝난 뒤부터 센다). */
        size_t getCount() const { return _listDelegate.size(); }

        /**
         * @brief 등록된 모든 델리게이트를 호출합니다.
         * @details broadcast 중의 해제는 항목에 표시만 하고, 추가는 따로 모아 두었다가 가장 바깥 broadcast 가 끝날 때 반영합니다.
         *          그동안 목록이 재할당되지 않고 부르는 델리게이트도 파괴되지 않으므로 항목을 복사하지 않고 그 자리에서 부릅니다.
         *          언리얼 `TMulticastDelegate::Broadcast` 도 호출 목록을 잠그고 해제를 끝난 뒤의 정리로 미룬다.
         */
        void broadcast( Args... args )
        {
            // 콜백이 다시 broadcast 를 부를 수 있으므로 깊이로 센다. 가장 바깥 호출만 미룬 일을 반영한다.
            ++_broadcastDepth;
            const size_t delegateCount = _listDelegate.size();
            for ( size_t entryIndex = 0; entryIndex < delegateCount; ++entryIndex )
            {
                const DelegateEntry& entry = _listDelegate[entryIndex];
                if ( entry._id == 0 || entry._delegate.isBound() == false )
                    continue;
                const ScopedMemoryTag memoryScope{ Memory::resolveSubscriberMemoryTag( entry._memoryTag ) };
                entry._delegate( args... );
            }
            endBroadcast();
        }

        /**
         * @brief 등록 순서대로 부르고 결과마다 @p onResult( R ) 를 부릅니다. @p onResult 가 true 를 돌려주면 남은 델리게이트는 부르지 않습니다. 멈췄으면 true 입니다.
         * @details 하나가 결정을 내는 알림(프레임 훅의 종료 코드)에 씁니다. 순회 중 구독 해제 · 추가 규칙은 `broadcast` 와 같습니다 — 호출부가 목록을 직접 훑으며
         *          순회 중 해제를 따로 막지 않게 하려고 둡니다(언리얼 `TMulticastDelegate` 는 반환 값을 버리므로 결과를 모으는 쪽이 손으로 훑는다).
         */
        template <typename ResultVisitor>
        bool broadcastUntil( ResultVisitor&& onResult, Args... args )
        {
            return broadcastUntilInOrder( false, onResult, args... );
        }

        /** @brief `broadcastUntil` 과 같고 나중에 더한 것부터 부릅니다(바깥 층이 안쪽 층보다 먼저 답하는 알림 — 리로드 직전 확인). */
        template <typename ResultVisitor>
        bool broadcastUntilReverse( ResultVisitor&& onResult, Args... args )
        {
            return broadcastUntilInOrder( true, onResult, args... );
        }

        /**
         * @brief 새 델리게이트를 등록하고 그 등록을 소유하는 구독을 반환합니다.
         * @details 구독이 사라지면 항목이 빠집니다. 반환값을 버리면 그 자리에서 풀리므로 받지 않는 호출은 컴파일되지 않습니다(`[[nodiscard]]`).
         *          값으로 받아 옮겨 담는다 — `const&` 로 받으면 더할 때마다 델리게이트 복사가 한 번 더 든다.
         */
        [[nodiscard]] Subscription add( delegate_type newDelegate )
        {
            const uint64 id = ++_lastID;
            ( _broadcastDepth > 0 ? _listPendingAdd : _listDelegate ).push_back( DelegateEntry{ id, Memory::getCurrentMemoryTag(), std::move( newDelegate ) } );
            return _subscriptionTarget.makeSubscription( id );
        }

        /** @brief 등록된 델리게이트를 모두 해제합니다. 그 구독들은 무효가 됩니다. */
        void removeAll()
        {
            _subscriptionTarget.detachAll();
            replaceEntries( {} );
        }

    private:
        friend struct MulticastDelegateTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief `broadcastUntil` · `broadcastUntilReverse` 의 몸통입니다. 순회 중 더한 항목은 이번 차례에 부르지 않습니다(시작할 때의 수만 본다). */
        template <typename ResultVisitor>
        bool broadcastUntilInOrder( bool bReverse, ResultVisitor& onResult, Args... args )
        {
            static_assert( std::is_void_v<R> == false, "broadcastUntil needs a result - use broadcast for void delegates" );
            ++_broadcastDepth;
            bool         bStopped      = false;
            const size_t delegateCount = _listDelegate.size();
            for ( size_t step = 0; step < delegateCount && bStopped == false; ++step )
            {
                const size_t         entryIndex = bReverse ? delegateCount - 1 - step : step;
                const DelegateEntry& entry      = _listDelegate[entryIndex]; // `broadcast` 와 같은 까닭으로 그 자리에서 부른다
                if ( entry._id == 0 || entry._delegate.isBound() == false )
                    continue;
                const ScopedMemoryTag memoryScope{ Memory::resolveSubscriberMemoryTag( entry._memoryTag ) };
                bStopped = onResult( entry._delegate( args... ) );
            }
            endBroadcast();
            return bStopped;
        }

        /** @brief broadcast 깊이를 내리고, 가장 바깥 호출이면 broadcast 중에 푼 항목을 빼고 더한 항목을 붙입니다. */
        void endBroadcast()
        {
            --_broadcastDepth;
            const bool bNothingPending = _removedCount == 0 && _listPendingAdd.empty();
            if ( _broadcastDepth > 0 || bNothingPending )
                return;
            _listDelegate = takeLiveEntries();
        }

        /** @brief 푼 표시(번호 0)가 없는 항목과 더할 항목을 이어 붙여 넘기고 이 객체의 목록을 비웁니다. */
        vector<DelegateEntry> takeLiveEntries()
        {
            vector<DelegateEntry> listLive = std::move( _listDelegate );
            _listDelegate.clear();
            if ( _removedCount > 0 )
            {
                VectorUtil::removeIf( listLive, []( const DelegateEntry& entry )
                { return entry._id == 0; } );
            }
            for ( DelegateEntry& entry : _listPendingAdd )
            {
                listLive.push_back( std::move( entry ) );
            }
            _listPendingAdd.clear();
            _removedCount = 0;
            return listLive;
        }

        /** @brief `takeLiveEntries` 의 복사 판입니다(원본은 그대로). */
        vector<DelegateEntry> copyLiveEntries() const
        {
            vector<DelegateEntry> listLive;
            listLive.reserve( _listDelegate.size() + _listPendingAdd.size() );
            for ( const DelegateEntry& entry : _listDelegate )
            {
                if ( entry._id != 0 )
                    listLive.push_back( entry );
            }
            for ( const DelegateEntry& entry : _listPendingAdd )
            {
                listLive.push_back( entry );
            }
            return listLive;
        }

        /** @brief 항목을 @p listNew 로 바꿉니다. broadcast 중이면 지금 항목에 푼 표시만 하고 새 항목은 끝난 뒤에 붙입니다. */
        void replaceEntries( vector<DelegateEntry>&& listNew )
        {
            if ( _broadcastDepth == 0 )
            {
                _listDelegate = std::move( listNew );
                _listPendingAdd.clear();
                _removedCount = 0;
                return;
            }
            for ( DelegateEntry& entry : _listDelegate )
            {
                markRemoved( entry );
            }
            _listPendingAdd = std::move( listNew );
        }

        /** @brief broadcast 중에 푼 항목을 표시합니다. 델리게이트는 끝날 때까지 살려 둔다(순회가 지금 부르고 있을 수 있다). */
        void markRemoved( DelegateEntry& entry )
        {
            if ( entry._id == 0 )
                return;
            entry._id = 0;
            ++_removedCount;
        }

        /**
         * @brief 바뀌지 않는 사본(여러 스레드가 함께 읽는 스냅샷)의 델리게이트를 모두 호출합니다.
         * @details `broadcast` 는 깊이 · 지연 제거 목록을 고쳐 한 객체를 여러 스레드가 동시에 부를 수 없다. 이 함수는 아무것도 고치지 않으므로
         *          `shared_ptr<const MulticastDelegate>` 로 나눠 준 사본을 생산자 여럿이 동시에 불러도 된다. 사본에는 add · remove 를 하지 않는다.
         */
        void broadcastSnapshot( Args... args ) const
        {
            const size_t delegateCount = _listDelegate.size();
            for ( size_t entryIndex = 0; entryIndex < delegateCount; ++entryIndex )
            {
                const DelegateEntry& entry = _listDelegate[entryIndex];
                if ( entry._delegate.isBound() == false )
                    continue;
                const ScopedMemoryTag memoryScope{ Memory::resolveSubscriberMemoryTag( entry._memoryTag ) };
                entry._delegate( args... );
            }
        }

        /** @brief 구독 @p id 가 풀렸습니다. broadcast 중이면 푼 표시만 하고 삭제는 끝난 뒤로 미룹니다. */
        void releaseSubscription( uint64 id )
        {
            if ( _broadcastDepth > 0 )
            {
                // 아직 붙지 않은 항목은 순회가 부르지 않으므로 바로 지운다
                if ( VectorUtil::removeSingleBy<&DelegateEntry::_id>( _listPendingAdd, id ) != 0 )
                    return;
                if ( DelegateEntry* pEntry = VectorUtil::findBy<&DelegateEntry::_id>( _listDelegate, id ) )
                    markRemoved( *pEntry );
                return;
            }
            VectorUtil::removeSingleBy<&DelegateEntry::_id>( _listDelegate, id );
        }

    private:
        vector<DelegateEntry> _listDelegate;   ///< broadcast 중에 푼 항목은 번호 0 인 채 끝날 때까지 남는다
        vector<DelegateEntry> _listPendingAdd; ///< broadcast 중에 더한 항목. 끝날 때 `_listDelegate` 뒤에 붙는다
        uint64                _lastID;         ///< 마지막에 낸 구독 번호. 항목과 함께 복사 · 이동된다(받은 항목의 번호와 겹치지 않게)
        uint32                _removedCount;   ///< `_listDelegate` 에서 푼 표시를 한 항목 수. 0 이면 끝날 때 목록을 훑지 않는다
        uint32                _broadcastDepth; ///< 중첩된 broadcast 깊이. 0 이 될 때만 미룬 일을 반영한다

        /** @brief 항목의 구독을 낸다. 맨 끝이라 먼저 닫힌다 — 항목이 사라지는 동안 풀리는 구독이 이 객체를 부르지 않는다. */
        Subscription::Target<uint64> _subscriptionTarget{ Subscription::Target<uint64>::ReleaseFunction::template create<&MulticastDelegate::releaseSubscription>( this ) };
    };

    // ------------------------------------------------------------------------------
    // 4) 잠금을 든 MulticastDelegate — 여러 스레드가 등록 · 해제 · 방송한다
    // ------------------------------------------------------------------------------
    /**
     * @class MulticastDelegate
     * @brief 여러 스레드가 등록 · 해제 · 방송하는 멀티캐스트(`MulticastDelegate<R( Args... ), mutex>`)입니다(로그 리스너 · 언어 바뀜 알림). 복사 · 이동은 막혀 있습니다(주인의 멤버로 둔다).
     * @details - 방송은 잠금 안에서 불변 사본의 참조만 잡고 잠금 밖에서 부릅니다. 리스너가 다시 등록 · 해제 · 방송해도 잠금을 쥔 채 남의 코드로 들어가지 않습니다.
     *            사본은 목록이 바뀐 뒤 첫 방송이 한 번 짓습니다(걸기 · 풀기마다 짓지 않아 N 번 걸어도 복사는 방송 때 한 번이다).
     *          - 리스너마다 풀림 표시와 지금 그 리스너를 부르는 중인 방송 수를 둡니다. 방송은 수를 올린 뒤 표시를 보고, 해제는 표시를 세운 뒤 수를 봅니다.
     *            그래서 해제가 돌아온 뒤에는 어느 스레드도 그 리스너를 부르지 않습니다 — 사본에 남아 있어도 건너뛰고, 부르는 중이면 해제가 끝날 때까지 기다립니다
     *            (편집기 콘솔 패널 파괴 · 모듈 언로드 뒤). 기다리는 대상이 그 리스너 하나라, 두 스레드가 서로의 방송 안에서 상대 멀티캐스트의 다른 구독을 풀어도 멈추지 않습니다
     *            (방송 전체를 기다리던 때는 서로를 끝없이 기다렸다). 서로 지금 실행 중인 리스너를 푸는 것만은 풀 수 없는 기다림이라 `kReleaseWaitReportMs` 마다 경고합니다.
     *          - 이것을 방송 중인 스레드가 해제하면 자기가 부르는 중일 수 있어 기다리지 않습니다. 그때 리스너(붙잡은 값)는 마지막 사본이 놓일 때 지워집니다.
     *          - 소멸은 다른 스레드에서 진행 중인 해제(그 안의 기다림 포함)가 끝난 뒤 멤버를 지웁니다(`Subscription::Target` 의 닫기).
     *          - 언리얼 `TTSMulticastDelegate` 도 같은 형식에 스레드 안전만 고른 별칭이다. 잠금 형식을 인자로 받으므로 이 헤더는 `mutex.h` 를 읽지 않는다(쓰는 쪽이 읽는다).
     */
    template <typename R, typename... Args, typename TLock>
    class MulticastDelegate<R( Args... ), TLock>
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
            uint64         _id;        ///< 구독 번호. 목록에 넣기 전에 `_mutex` 안에서 정한다
            delegate_type  _delegate;  ///< 부를 델리게이트
            MemoryTag      _memoryTag; ///< 구독한 때의 할당 태그. 부르는 동안 건다(`Memory::resolveSubscriberMemoryTag`)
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

        using ListenerList       = vector<shared_ptr<Listener>>;
        using SubscriptionTarget = Subscription::Target<uint64>;

    public:
        /** @brief 해제가 실행 중인 리스너를 기다리는 한 번의 잠듦(ms)과 알림 주기입니다. 기다림은 끝날 때까지 하고, 오래 걸리면 멈춘 리스너일 수 있다고 주기마다 알린다. */
        static constexpr uint32 kReleaseWaitStepMs   = 10;
        static constexpr uint32 kReleaseWaitReportMs = 10000; ///< 기다림이 이만큼 이어지면 알린다(포기하지 않는다)

        MulticastDelegate()
            : _mutex{}
            , _listListener{}
            , _lastID{ 0 }
            , _pSnapshot{}
            , _bBound{ SW_FALSE }
        {
        }
        MulticastDelegate( const MulticastDelegate& )            = delete;
        MulticastDelegate& operator=( const MulticastDelegate& ) = delete;
        MulticastDelegate( MulticastDelegate&& )                 = delete;
        MulticastDelegate& operator=( MulticastDelegate&& )      = delete;

        ~MulticastDelegate() = default;

        /** @brief 델리게이트를 등록하고 그 등록을 소유하는 구독을 돌려줍니다. 비어 있으면 빈 구독입니다. */
        [[nodiscard]] Subscription add( delegate_type newDelegate )
        {
            if ( newDelegate.isBound() == false )
                return {};
            shared_ptr<Listener> pListener = sw::make_shared<Listener>( std::move( newDelegate ) ); // 할당은 잠금 밖에서
            scoped_lock<TLock>   lock{ _mutex };
            const uint64         id = ++_lastID;
            pListener->_id          = id;
            _listListener.push_back( std::move( pListener ) );
            _pSnapshot.reset();
            _bBound.store( true, std::memory_order_release );
            return _subscriptionTarget.makeSubscription( id );
        }

        /** @brief 하나라도 등록돼 있으면 true 입니다. 잠금 없이 읽습니다(방송 전에 비싼 인자를 만들지 정할 때 쓴다). */
        bool isBound() const { return _bBound.load( std::memory_order_acquire ); }

        /** @brief 등록된 델리게이트를 모두 부릅니다(잠금 밖에서, 등록 순서). 어느 스레드에서나 부를 수 있습니다. 방송이 시작된 뒤 풀린 리스너는 건너뜁니다. */
        void broadcast( Args... args )
        {
            shared_ptr<ListenerList> pSnapshot;
            {
                scoped_lock<TLock> lock{ _mutex };
                if ( _listListener.empty() )
                    return;
                if ( _pSnapshot == nullptr ) // 목록이 바뀐 뒤 첫 방송만 사본을 짓는다
                    _pSnapshot = sw::make_shared<ListenerList>( _listListener );
                pSnapshot = _pSnapshot;
            }
            const SubscriptionTarget::ScopedBroadcast scope{ _subscriptionTarget };
            for ( const shared_ptr<Listener>& pListener : *pSnapshot )
            {
                Listener& listener = *pListener;
                // 수를 올린 뒤에 풀림 표시를 본다. 해제는 표시를 세운 뒤에 수를 본다 — 둘 가운데 하나는 반드시 상대를 본다.
                listener._callCount.fetch_add( 1, std::memory_order_seq_cst );
                if ( listener._bReleased.load( std::memory_order_seq_cst ) == false )
                {
                    const ScopedMemoryTag memoryScope{ Memory::resolveSubscriberMemoryTag( listener._memoryTag ) };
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
                scoped_lock<TLock> lock{ _mutex };
                if ( _listListener.empty() )
                    return;
                listRemoved = _listListener;
                for ( const shared_ptr<Listener>& pListener : listRemoved )
                {
                    pListener->_bReleased.store( true, std::memory_order_seq_cst );
                }
                _bBound.store( false, std::memory_order_release );
            }
            if ( _subscriptionTarget.isInBroadcastOnThisThread() == false ) // `releaseSubscription` 과 같은 까닭
            {
                for ( const shared_ptr<Listener>& pListener : listRemoved )
                {
                    waitForCalls( *pListener );
                }
            }
            const uint64       lastRemovedID = listRemoved.back()->_id; // 번호는 늘기만 한다. 기다리는 사이 더해진 것은 이보다 크다
            scoped_lock<TLock> lock{ _mutex };
            (void)VectorUtil::removeIf( _listListener, [lastRemovedID]( const shared_ptr<Listener>& pListener )
            { return pListener->_id <= lastRemovedID; } );
            if ( _listListener.empty() )
            {
                _subscriptionTarget.detachAll();
            }
            else
            {
                for ( const shared_ptr<Listener>& pListener : listRemoved )
                {
                    _subscriptionTarget.detach( pListener->_id );
                }
            }
            _pSnapshot.reset();
            _bBound.store( _listListener.empty() == false, std::memory_order_release );
        }

    private:
        /** @brief 구독 @p id 가 풀렸습니다. 리스너를 떼고, 다른 스레드가 그 리스너를 부르는 중이면 끝나기를 기다립니다. */
        void releaseSubscription( uint64 id )
        {
            optional<shared_ptr<Listener>> removed;
            {
                scoped_lock<TLock> lock{ _mutex };
                removed = VectorUtil::extractBy<&Listener::_id>( _listListener, id );
                if ( removed.has_value() == false )
                    return; // `removeAll` 이 부르는 방송을 기다린 뒤 비웠다
                _pSnapshot.reset();
                _bBound.store( _listListener.empty() == false, std::memory_order_release );
            }
            Listener& listener = **removed;
            listener._bReleased.store( true, std::memory_order_seq_cst );
            if ( _subscriptionTarget.isInBroadcastOnThisThread() ) // 이것을 방송 중인 스레드는 자기가 부르는 중일 수 있다(자기를 기다리게 된다)
                return;
            waitForCalls( listener );
            // 부르는 방송이 없고 다시 생기지도 않는다. 사본이 리스너를 아직 들고 있어도 붙잡은 값은 해제가 돌아오기 전에 지운다(모듈 언로드 뒤에 남지 않는다).
            listener._delegate = delegate_type{};
        }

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
        mutable TLock                       _mutex;                  ///< 목록 · 사본을 지키는 잎 잠금(남의 코드를 부르는 동안 쥐지 않는다)
        ListenerList _listListener          SW_GUARDED_BY( _mutex ); ///< 등록 순서의 리스너
        uint64 _lastID                      SW_GUARDED_BY( _mutex ); ///< 마지막에 낸 구독 번호
        shared_ptr<ListenerList> _pSnapshot SW_GUARDED_BY( _mutex ); ///< 방송이 잡는 사본(만든 뒤 고치지 않는다). 목록이 바뀌면 비우고 다음 방송이 다시 짓는다
        atomic<bool>                        _bBound;                 ///< `isBound` — 잠금 없이 읽는다

        /** @brief 리스너의 구독을 낸다. 맨 끝이라 먼저 닫힌다 — 다른 스레드에서 진행 중인 해제(그 안의 기다림 포함)가 끝난 뒤 위 멤버가 사라진다. */
        SubscriptionTarget _subscriptionTarget{ SubscriptionTarget::ReleaseFunction::template create<&MulticastDelegate::releaseSubscription>( this ) };
    };

    /** @brief 배포에 없는 개발 알림(`MulticastDelegate<build::PresentInDev<R( Args... )>, mutex>`)입니다. 듣는 쪽이 없어 `add` 는 빈 구독이고 `broadcast` 는 아무것도 하지 않는다. */
    template <typename R, typename... Args, typename TLock>
    class MulticastDelegate<build::AbsentInShipping<R( Args... )>, TLock>
    {
    public:
        [[nodiscard]] Subscription add( const Delegate<R( Args... )>& ) { return {}; }
        void                       broadcast( Args... ) {}
    };
} // namespace sw

/** @brief Delegate 별칭을 선언합니다. */
#define SW_DECLARE_DELEGATE( ReturnType, DelegateName, ... ) using DelegateName = sw::Delegate<ReturnType( __VA_ARGS__ )>
/** @brief MulticastDelegate 별칭을 선언합니다. */
#define SW_DECLARE_MULTI_CAST_DELEGATE( ReturnType, DelegateName, ... ) using DelegateName = sw::MulticastDelegate<ReturnType( __VA_ARGS__ )>
// 델리게이트에 함수를 붙일 때는 아래 셋을 쓴다(린트 cpp-style 가 맨 create 를 막는다).
// `template` 은 의존 형식(`OnlineReplyDelegate<TReply>`)에도 같은 매크로를 쓰게 한다 — C++11 부터 템플릿 밖에서도 허용된다.
/** @brief 자유 함수를 델리게이트에 붙입니다. */
#define SW_DELEGATE_FUNCTION( DelegateName, Func ) DelegateName::template create<Func>()
/** @brief 멤버 함수를 델리게이트에 붙입니다. */
#define SW_DELEGATE_METHOD( DelegateName, Method, Instance ) DelegateName::template create<Method>( Instance )
/** @brief 람다 · 함수 객체를 델리게이트에 붙입니다. */
#define SW_DELEGATE_LAMBDA( DelegateName, ... ) DelegateName::create( __VA_ARGS__ )
