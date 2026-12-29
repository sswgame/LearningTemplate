#include "pch.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/Delegate/LockedMulticastDelegate.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Delegate/WeakRef.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Framework/ThreadTestAccess.h"

namespace sw
{
    /** @struct MulticastDelegateImplTestAccess @brief `MulticastDelegateImpl` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MulticastDelegateImplTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) broadcastSnapshot( Object& self, Args&&... args )
        {
            return self.broadcastSnapshot( std::forward<Args>( args )... );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDelegate )

static int32 s_TestValue{ 0 };
namespace
{
    /** @brief 자유 함수 델리게이트가 누적할 값을 더합니다. */
    void freeFunctionTest( int32 amount )
    {
        s_TestValue += amount;
    }

    /** @brief 살아 있는 개수를 세는 캡처입니다. 이동 생성자가 없어 "옮기기" 가 복사다(참조 카운트 핸들이 흔히 그렇다). */
    struct DelegateLiveCapture
    {
        static inline int32 s_liveCount = 0;

        DelegateLiveCapture() noexcept { ++s_liveCount; }
        DelegateLiveCapture( const DelegateLiveCapture& ) noexcept { ++s_liveCount; }
        DelegateLiveCapture& operator=( const DelegateLiveCapture& ) noexcept = default;
        ~DelegateLiveCapture() { --s_liveCount; }
    };

    /** @brief 포인터 넷(32 B)을 든 함수 객체입니다. 엔진 래퍼의 틱 뒤 일(매니저 포인터 + 컴포넌트 핸들 + 빈 함수 객체)과 크기가 같다. 불린 자리(`this`)를 적는다. */
    struct FourPointerCallable
    {
        static inline const void* s_pCalledFrom = nullptr;

        const void* _pFirst{ nullptr };
        const void* _pSecond{ nullptr };
        const void* _pThird{ nullptr };
        const void* _pFourth{ nullptr };

        void operator()() const { s_pCalledFrom = this; }
    };

    /** @brief 포인터 다섯을 든 함수 객체입니다(64 비트에서 40 B — `this` + 글 하나 + 값 하나인 캡처와 크기가 같다). 불린 자리를 적는다. */
    struct FivePointerCallable
    {
        static inline const void* s_pCalledFrom = nullptr;

        const void* _arrPointer[5]{};

        void operator()() const { s_pCalledFrom = this; }
    };

    /** @brief 포인터 여섯을 든 함수 객체입니다(64 비트에서 48 B — 검사 구성의 `string` 하나와 같다). 인라인 버퍼를 넘는다. */
    struct SixPointerCallable
    {
        const void* _arrPointer[6]{};

        void operator()() const {}
    };

    /** @brief 이동이 noexcept 가 아닌 작은 함수 객체입니다. 버퍼 안에 둘 수 없다(델리게이트 이동은 noexcept). */
    struct ThrowingMoveCallable
    {
        ThrowingMoveCallable() = default;
        ThrowingMoveCallable( const ThrowingMoveCallable& ) {}

        void operator()() const {}
    };

    // 넘는 캡처는 `create` 의 static_assert 로 컴파일되지 않는다 — 그 조건을 트레이트로 못박는다(실패하는 인스턴스화는 테스트에 둘 수 없다).
    static_assert( sw::Delegate<void()>::kStoresInline<SixPointerCallable> == false );
    static_assert( sw::Delegate<void()>::kStoresInline<ThrowingMoveCallable> == false );
    static_assert( sw::Delegate<void()>::kStoresInline<sw::Delegate<void()>> == false ); // 델리게이트를 든 람다는 늘 넘는다

    /** @brief 넘는 캡처 대신 쓰는 꼴입니다: 상태를 구조체 하나에 모으고 멤버 함수로 붙인다. 글 · 목록을 값으로 든다. */
    struct DelegateBoundState
    {
        sw::string        _label;
        sw::vector<int32> _listValue;
        int32             _sum{ 0 };

        void add( int32 amount )
        {
            _sum += amount;
            _listValue.push_back( amount );
        }
    };

    /** @brief 구독을 내고 풀린 수를 세는 출처입니다(여러 스레드가 동시에 만들고 푸는 목록 잠금 확인용). */
    class CountingSubscriptionSourceImpl : public sw::SubscriptionSource
    {
    public:
        CountingSubscriptionSourceImpl()                                                   = default;
        CountingSubscriptionSourceImpl( const CountingSubscriptionSourceImpl& )            = delete;
        CountingSubscriptionSourceImpl& operator=( const CountingSubscriptionSourceImpl& ) = delete;

        sw::Subscription issue() { return issueSubscription( _nextID.fetch_add( 1 ) + 1 ); }
        void             detach( uint64 id ) { detachSubscription( id ); }
        uint32           getReleasedCount() const { return _releasedCount.load(); }

    protected:
        ~CountingSubscriptionSourceImpl() = default;

    protected:
        void releaseSubscription( uint64 id ) override
        {
            (void)id;
            _releasedCount.fetch_add( 1 );
        }

    private:
        sw::atomic<uint64> _nextID{ 0 };
        sw::atomic<uint32> _releasedCount{ 0 };
    };
    using CountingSubscriptionSource = sw::SubscriptionSourceOf<CountingSubscriptionSourceImpl>;

    class TestSubscriptionSourceImpl;
    using TestSubscriptionSource = sw::SubscriptionSourceOf<TestSubscriptionSourceImpl>;

    /** @brief 출처 밖에서 해제를 지켜보는 상태입니다 — 출처가 사라진 뒤에도 테스트가 읽는다. */
    struct ReleaseTestState
    {
        sw::atomic<uint32>                       _releasedCount{ 0 };
        sw::atomic<bool>                         _bEntered{ false };           ///< 해제가 `releaseSubscription` 에 들어왔다
        sw::atomic<bool>                         _bReleaseHeld{ false };       ///< 서 있으면 해제가 안에서 기다린다(진행 중인 해제를 붙잡아 둔다)
        sw::unique_ptr<TestSubscriptionSource>* _pSourceToDestroy{ nullptr }; ///< 주면 해제 안에서 이 출처를 지운다(자기 해제 안에서 닫기)
    };

    /** @brief 해제가 파생 멤버를 만지고, 붙잡기(`ReleaseTestState::_bReleaseHeld`)가 서 있으면 해제 안에서 기다리는 출처입니다. 래퍼(`SubscriptionSourceOf`)가 멤버보다 먼저 닫는다. */
    class TestSubscriptionSourceImpl : public sw::SubscriptionSource
    {
    public:
        explicit TestSubscriptionSourceImpl( ReleaseTestState& testState )
            : _testState{ testState }
        {
        }
        TestSubscriptionSourceImpl( const TestSubscriptionSourceImpl& )            = delete;
        TestSubscriptionSourceImpl& operator=( const TestSubscriptionSourceImpl& ) = delete;

        sw::Subscription issue() { return issueSubscription( ++_nextID ); }

    protected:
        ~TestSubscriptionSourceImpl() = default;

    protected:
        void releaseSubscription( uint64 id ) override
        {
            (void)id;
            ReleaseTestState& testState = _testState;
            _releasedHere.fetch_add( 1 ); // 파생 멤버 — 출처가 소멸한 뒤라면 ASan 이 해제 뒤 사용으로 잡는다
            testState._bEntered.store( true );
            while ( testState._bReleaseHeld.load() )
            {
                sw::ThreadUtil::yield();
            }
            testState._releasedCount.fetch_add( 1 );
            if ( testState._pSourceToDestroy != nullptr )
                testState._pSourceToDestroy->reset(); // 이 객체를 지운다 — 아래로 멤버를 만지지 않는다
        }

    private:
        ReleaseTestState&      _testState;
        uint64             _nextID{ 0 };
        sw::atomic<uint32> _releasedHere{ 0 };
    };

    /** @brief 래퍼(`SubscriptionSourceOf`) 없이 공개 소멸자를 둔 파생입니다. 닫기는 private 이라 부를 수 없다(자식 역할 `OpenSourceChild` 만 쓴다 — 기반 소멸자가 멈춰야 한다). */
    class OpenSubscriptionSource final : public sw::SubscriptionSource
    {
    public:
        sw::Subscription issue() { return issueSubscription( 1 ); }

    protected:
        void releaseSubscription( uint64 id ) override { (void)id; }

    };

    /** @brief 닫기를 빠뜨린 출처의 자식 시한(초) — Debug 의 자식 App 기동(몇 초)을 덮는다. */
    constexpr sw::Duration kOpenSourceChildTimeout = sw::Duration::fromSeconds( 120 );

    // 출처 구현은 래퍼만 지운다 — 구현을 바로 만들어 지우는 코드는 컴파일되지 않는다(닫기를 빠뜨릴 길이 없다).
    static_assert( std::is_destructible_v<sw::MulticastDelegateImpl<void()>> == false );
    static_assert( std::is_destructible_v<sw::LockedMulticastDelegateImpl<void()>> == false );
    static_assert( std::is_destructible_v<sw::SubscriptionListImpl<uint64>> == false );
    static_assert( std::is_destructible_v<CountingSubscriptionSourceImpl> == false );
    static_assert( std::is_destructible_v<sw::MulticastDelegate<void()>> && std::is_nothrow_move_constructible_v<sw::MulticastDelegate<void()>> );
    static_assert( std::is_destructible_v<sw::SubscriptionList<>> );

    /** @brief 약한 참조의 대상입니다(화면이 빌리는 모델 자리). */
    struct WeakRefTarget
    {
        int32             _value{ 7 };
        sw::WeakRefSource _weakRefSource;

        sw::WeakRefSource& getWeakRefSource() { return _weakRefSource; }
    };
} // namespace

struct DummyListener
{
    int32 _value{ 0 };
    /** @brief 멤버 함수 델리게이트가 누적할 값을 더합니다. */
    void memberFunc( int32 amount )
    {
        _value += amount;
    }
};

// ------------------------------------------------------------------------------
// 1) Core_Delegate — 단일·멀티캐스트
// ------------------------------------------------------------------------------
/**
 * @brief [DelegateTest] 단일 델리게이트 자유 함수
 */
SW_TEST_CASE( DelegateTest, SingleDelegateFreeFunction )
{
    s_TestValue                     = 0;
    sw::Delegate<void( int32 )> del = SW_DELEGATE_FUNCTION( sw::Delegate<void( int32 )>, freeFunctionTest );
    SW_EXPECT_TRUE( del.isBound() );

    del( 10 );
    SW_EXPECT_EQUAL( 10, s_TestValue );
}

/**
 * @brief [DelegateTest] 단일 델리게이트 멤버 함수
 */
SW_TEST_CASE( DelegateTest, SingleDelegateMemberFunction )
{
    DummyListener               listener;
    sw::Delegate<void( int32 )> del = SW_DELEGATE_METHOD( sw::Delegate<void( int32 )>, &DummyListener::memberFunc, &listener );
    SW_EXPECT_TRUE( del.isBound() );

    del( 25 );
    SW_EXPECT_EQUAL( 25, listener._value );
}

// ------------------------------------------------------------------------------
// 2) 멀티캐스트 — 브로드캐스트·제거·핸들
// ------------------------------------------------------------------------------
/**
 * @brief [DelegateTest] 멀티캐스트 델리게이트 브로드캐스트
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateBroadcast )
{
    s_TestValue = 0;
    DummyListener listener;

    sw::MulticastDelegate<void( int32 )> multiDel;
    SW_EXPECT_FALSE( multiDel.isBound() );

    const sw::Subscription freeSubscription   = multiDel.add( SW_DELEGATE_FUNCTION( sw::Delegate<void( int32 )>, freeFunctionTest ) );
    const sw::Subscription memberSubscription = multiDel.add( SW_DELEGATE_METHOD( sw::Delegate<void( int32 )>, &DummyListener::memberFunc, &listener ) );
    SW_EXPECT_TRUE( multiDel.isBound() );

    multiDel.broadcast( 5 );
    SW_EXPECT_EQUAL( 5, s_TestValue );
    SW_EXPECT_EQUAL( 5, listener._value );
}

/**
 * @brief [DelegateTest] 구독을 풀면(`reset`) 그 항목만 빠진다
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateRemoveSingle )
{
    s_TestValue = 0;

    sw::MulticastDelegate<void( int32 )> multiDel;
    sw::Subscription                     subscription = multiDel.add( SW_DELEGATE_FUNCTION( sw::Delegate<void( int32 )>, freeFunctionTest ) );
    SW_EXPECT_TRUE( multiDel.isBound() );
    SW_EXPECT_TRUE( subscription.isActive() );

    subscription.reset();
    SW_EXPECT_FALSE( multiDel.isBound() );
    SW_EXPECT_FALSE( subscription.isActive() );

    multiDel.broadcast( 99 );
    SW_EXPECT_EQUAL( 0, s_TestValue );
}

/**
 * @brief [DelegateTest] 사본에 더한 구독을 풀면 그 항목만 빠지고 복사해 온 항목은 남는다
 * @details 구독 번호는 인스턴스마다 매긴다. 사본이 번호를 처음부터 다시 매기면 새 구독이 복사해 온 항목과 같은 번호를 받아, 풀 때 복사해 온 항목이 빠진다.
 */
SW_TEST_CASE( DelegateTest, CopiedMulticastIssuesNumbersPastTheCopiedEntries )
{
    int32                                copiedCount{ 0 };
    int32                                addedCount{ 0 };
    sw::MulticastDelegate<void( int32 )> source;
    const sw::Subscription               sourceSubscription = source.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&copiedCount]( int32 )
    { ++copiedCount; } ) );

    sw::MulticastDelegate<void( int32 )> copy{ source };
    sw::Subscription                     addedSubscription = copy.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&addedCount]( int32 )
    { ++addedCount; } ) );
    addedSubscription.reset();

    copy.broadcast( 0 );
    SW_EXPECT_TRUE_MSG( copiedCount == 1, "사본에 더한 구독을 풀었더니 복사해 온 항목이 빠졌다 — 사본이 같은 번호를 다시 냈다" );
    SW_EXPECT_EQUAL( 0, addedCount );
}

/**
 * @brief [DelegateTest] 멀티캐스트 델리게이트 전체 제거
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateRemoveAll )
{
    s_TestValue = 0;
    DummyListener listener;

    sw::MulticastDelegate<void( int32 )> multiDel;
    const sw::Subscription               freeSubscription   = multiDel.add( SW_DELEGATE_FUNCTION( sw::Delegate<void( int32 )>, freeFunctionTest ) );
    const sw::Subscription               memberSubscription = multiDel.add( SW_DELEGATE_METHOD( sw::Delegate<void( int32 )>, &DummyListener::memberFunc, &listener ) );
    SW_EXPECT_TRUE( multiDel.isBound() );

    multiDel.removeAll();
    SW_EXPECT_FALSE( multiDel.isBound() );
    SW_EXPECT_FALSE_MSG( freeSubscription.isActive(), "removeAll 이 비운 항목의 구독이 아직 살아 있다고 답한다" );

    multiDel.broadcast( 10 );
    SW_EXPECT_EQUAL( 0, s_TestValue );
    SW_EXPECT_EQUAL( 0, listener._value );
}

/**
 * @brief [DelegateTest] 멀티캐스트 델리게이트 람다
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateLambda )
{
    int32 capturedA{ 0 };
    int32 capturedB{ 0 };

    sw::MulticastDelegate<void( int32 )> multiDel;
    const sw::Subscription               subscriptionA = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&]( int32 amount )
    { capturedA += amount; } ) );
    const sw::Subscription               subscriptionB = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&]( int32 amount )
    { capturedB += amount * 2; } ) );
    SW_EXPECT_TRUE( multiDel.isBound() );

    multiDel.broadcast( 3 );
    SW_EXPECT_EQUAL( 3, capturedA );
    SW_EXPECT_EQUAL( 6, capturedB );
}

/**
 * @brief [DelegateTest] 멀티캐스트 델리게이트 다중 브로드캐스트
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateMultipleBroadcasts )
{
    s_TestValue = 0;

    sw::MulticastDelegate<void( int32 )> multiDel;
    const sw::Subscription               subscription = multiDel.add( SW_DELEGATE_FUNCTION( sw::Delegate<void( int32 )>, freeFunctionTest ) );

    multiDel.broadcast( 10 );
    multiDel.broadcast( 20 );
    multiDel.broadcast( 30 );

    SW_EXPECT_EQUAL( 60, s_TestValue );
}

/**
 * @brief [DelegateTest] 구독자가 먼저 사라지면 항목이 빠진다(구독의 소멸이 해제다)
 */
SW_TEST_CASE( DelegateTest, SubscriberDestroyedFirstRemovesTheEntry )
{
    int32                                amount{ 0 };
    sw::MulticastDelegate<void( int32 )> multiDel;

    {
        const sw::Subscription subscription = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&]( int32 delta )
        { amount += delta; } ) );
        SW_EXPECT_TRUE( subscription.isActive() );

        multiDel.broadcast( 100 );
        SW_EXPECT_EQUAL( 100, amount );
    }
    SW_EXPECT_FALSE( multiDel.isBound() );
    multiDel.broadcast( 50 );
    SW_EXPECT_EQUAL( 100, amount );
}

/**
 * @brief [DelegateTest] 출처가 먼저 사라지면 구독이 무효가 되고, 그 뒤 구독의 소멸 · `reset` 은 아무것도 하지 않는다
 * @details 출처의 침입형 목록이 소멸 때 살아 있는 구독의 출처 칸을 비운다. 비우지 않으면 구독의 소멸이 사라진 출처를 부른다(UAF).
 */
SW_TEST_CASE( DelegateTest, SourceDestroyedFirstInvalidatesTheSubscription )
{
    sw::Subscription first;
    sw::Subscription second;
    {
        sw::MulticastDelegate<void()> multiDel;
        first  = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []() {} ) );
        second = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []() {} ) );
        SW_EXPECT_TRUE( first.isActive() );
        SW_EXPECT_TRUE( second.isActive() );
    }
    SW_EXPECT_FALSE( first.isActive() );
    SW_EXPECT_FALSE( second.isActive() );
    first.reset(); // 사라진 출처를 부르지 않아야 한다(ASan · Debug 힙 검사가 잡는다)
}

/**
 * @brief [DelegateTest] 구독을 옮기면 등록이 따라가고, 옮긴 원본의 소멸은 아무것도 풀지 않는다
 * @details 이동은 출처 목록의 자리를 새 객체로 고친다. 고치지 않으면 출처가 사라질 때 옮긴 원본(이미 사라진 지역)의 칸을 쓴다.
 *          `vector<Subscription>` 이 재할당하며 옮기는 경우와 출처 자체를 옮기는 경우도 같이 본다.
 */
SW_TEST_CASE( DelegateTest, MovingSubscriptionKeepsTheRegistration )
{
    int32                         callCount = 0;
    sw::MulticastDelegate<void()> multiDel;

    sw::vector<sw::Subscription> listSubscription;
    for ( int32 index = 0; index < 8; ++index )
    {
        // 재할당이 여러 번 일어나도록 하나씩 넣는다
        listSubscription.push_back( multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&callCount]()
        { ++callCount; } ) ) );
    }
    multiDel.broadcast();
    SW_EXPECT_EQUAL( 8, callCount );

    sw::Subscription moved = std::move( listSubscription[3] );
    SW_EXPECT_FALSE( listSubscription[3].isActive() );
    SW_EXPECT_TRUE( moved.isActive() );
    listSubscription.erase( listSubscription.begin() + 3 ); // 옮긴 원본의 소멸 — 아무것도 풀지 않는다
    callCount = 0;
    multiDel.broadcast();
    SW_EXPECT_EQUAL( 8, callCount );

    // 출처를 옮기면 구독이 새 출처를 가리킨다 — 새 출처에서 풀린다
    sw::MulticastDelegate<void()> movedSource{ std::move( multiDel ) };
    moved.reset();
    callCount = 0;
    movedSource.broadcast();
    SW_EXPECT_EQUAL( 7, callCount );

    listSubscription.clear();
    SW_EXPECT_FALSE( movedSource.isBound() );
}

/**
 * @brief [DelegateTest] 여러 스레드가 한 출처의 구독을 동시에 만들고 옮기고 풀어도 목록이 깨지지 않는다(출처의 목록 잠금)
 * @details 로그 리스너처럼 등록 · 해제가 아무 스레드에서나 오는 출처가 쓴다. 목록이 깨지면 풀린 수가 맞지 않거나 출처 소멸이 사라진 구독을 쓴다.
 */
SW_TEST_CASE( DelegateTest, SubscriptionsFromManyThreadsKeepTheListConsistent )
{
    constexpr int32            kThreadCount     = 4;
    constexpr int32            kRoundsPerThread = 500;
    CountingSubscriptionSource source;
    sw::vector<sw::thread>    listWorker;
    for ( int32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        listWorker.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&source]()
        {
            for ( int32 round = 0; round < kRoundsPerThread; ++round )
            {
                sw::Subscription first  = source.issue();
                sw::Subscription second = source.issue();
                sw::Subscription moved  = std::move( first ); // 옮기기도 이웃을 고친다
                second.reset();
            }
        } );
    }
    for ( sw::thread& worker : listWorker )
    {
        worker.join();
    }
    SW_EXPECT_EQUAL( static_cast<uint32>( kThreadCount * kRoundsPerThread * 2 ), source.getReleasedCount() );

    // 스레드가 끝난 뒤에도 출처는 새 구독을 낸다(목록이 빈 채로 남았다)
    const sw::Subscription leftover = source.issue();
    SW_EXPECT_TRUE( leftover.isActive() );
}

/**
 * @brief [DelegateTest] 출처가 구독 하나만 무효화하면(한 번 쓰고 끝난 등록) 그 구독만 꺼지고, 그 뒤 풀어도 해제를 부르지 않으며 이웃 구독은 그대로다
 */
SW_TEST_CASE( DelegateTest, DetachingOneSubscriptionLeavesTheOthers )
{
    CountingSubscriptionSource source;
    sw::Subscription           first  = source.issue(); // id 1
    sw::Subscription           second = source.issue(); // id 2
    source.detach( 1 );
    SW_EXPECT_FALSE( first.isActive() );
    SW_EXPECT_TRUE( second.isActive() );
    first.reset();
    SW_EXPECT_EQUAL( 0u, source.getReleasedCount() );
    second.reset();
    SW_EXPECT_EQUAL( 1u, source.getReleasedCount() );
}

struct ConstListener
{
    int32 compute( int32 a, int32 b ) const
    {
        return a + b;
    }
};

/**
 * @brief [DelegateTest] 델리게이트 전체 커버리지
 */
SW_TEST_CASE( DelegateTest, DelegateFullCoverage )
{
    sw::Delegate<int32( int32, int32 )> nullDel;
    SW_EXPECT_FALSE( nullDel.isBound() );
    SW_EXPECT_TRUE( nullDel == nullptr );

    ConstListener                       listener;
    sw::Delegate<int32( int32, int32 )> del = SW_DELEGATE_METHOD( sw::Delegate<int32( int32, int32 )>, &ConstListener::compute, &listener );

    SW_EXPECT_TRUE( del.isBound() );
    SW_EXPECT_TRUE( del != nullptr );
    SW_EXPECT_EQUAL( 15, del( 7, 8 ) );

    sw::Delegate<int32( int32, int32 )> delSame = SW_DELEGATE_METHOD( sw::Delegate<int32( int32, int32 )>, &ConstListener::compute, &listener );
    SW_EXPECT_TRUE( del == delSame );

    sw::MulticastDelegate<void( int32 )> multiDel;
    int32                                amount{ 0 };
    sw::Delegate<void( int32 )>          delLambda = SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&]( int32 delta )
    { amount += delta; } );

    sw::Subscription subscription = multiDel.add( delLambda );
    multiDel.broadcast( 20 );
    SW_EXPECT_EQUAL( 20, amount );

    subscription.reset();
    multiDel.broadcast( 30 );
    SW_EXPECT_EQUAL( 20, amount );
}

/**
 * @brief [DelegateTest] MulticastDelegate 브로드캐스트 도중 자기 자신 또는 후속 리스너 remove 시 안전성 검증
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateDeferredRemoveDuringBroadcast )
{
    sw::MulticastDelegate<void()> multiDel;
    int32                         firstCallCount  = 0;
    int32                         secondCallCount = 0;

    sw::Subscription subscriptionA;
    sw::Subscription subscriptionB;

    subscriptionA = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&]()
    {
        firstCallCount++;
        // A 실행 중 B의 구독을 푼다 -> B는 unbind되어 이번 브로드캐스트 및 다음 브로드캐스트에서 실행되지 않아야 함
        subscriptionB.reset();
    } ) );

    subscriptionB = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&]()
    {
        secondCallCount++;
    } ) );

    multiDel.broadcast();
    SW_EXPECT_EQUAL( 1, firstCallCount );
    SW_EXPECT_EQUAL( 0, secondCallCount );

    multiDel.broadcast();
    SW_EXPECT_EQUAL( 2, firstCallCount );
    SW_EXPECT_EQUAL( 0, secondCallCount );
}

/**
 * @brief [DelegateTest] broadcast 는 항목을 복사하지 않고 그 자리에서 부른다. 콜백이 자기 구독을 풀고 항목을 여럿 더해도 부르고 있는 델리게이트는 살아 있고,
 *        더한 항목은 끝난 뒤에 붙어 다음 broadcast 부터 불린다(캡처는 항목 안 인라인 버퍼에 있어 목록이 재할당되면 ASan 이 해제 뒤 사용을 잡는다)
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateAddAndRemoveInsideBroadcastKeepsCalleeAlive )
{
    struct BroadcastTestState
    {
        sw::MulticastDelegate<void()> _multiDel;
        sw::vector<sw::Subscription>  _listAdded;
        sw::Subscription              _self;
        int32                         _selfCallCount{ 0 };
        int32                         _addedCallCount{ 0 };
        int32                         _markerAfterReset{ 0 };
        size_t                        _countInsideBroadcast{ 0 };
    };
    BroadcastTestState testState;

    testState._self = testState._multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&testState, marker = int32{ 1234 }]()
    {
        ++testState._selfCallCount;
        testState._self.reset();
        for ( int32 addIndex = 0; addIndex < 64; ++addIndex )
        {
            testState._listAdded.push_back( testState._multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&testState]()
            { ++testState._addedCallCount; } ) ) );
        }
        testState._listAdded.front().reset(); // 아직 붙지 않은 항목을 푼다
        testState._markerAfterReset     = marker;
        testState._countInsideBroadcast = testState._multiDel.getCount();
    } ) );

    testState._multiDel.broadcast();
    SW_EXPECT_EQUAL( 1, testState._selfCallCount );
    SW_EXPECT_EQUAL( 1234, testState._markerAfterReset );            // 자기 구독을 푼 뒤에도 캡처가 살아 있다
    SW_EXPECT_EQUAL( size_t{ 1 }, testState._countInsideBroadcast ); // 더한 항목은 끝난 뒤에 붙는다
    SW_EXPECT_EQUAL( 0, testState._addedCallCount );
    SW_EXPECT_EQUAL( size_t{ 63 }, testState._multiDel.getCount() );

    testState._multiDel.broadcast();
    SW_EXPECT_EQUAL( 1, testState._selfCallCount );
    SW_EXPECT_EQUAL( 63, testState._addedCallCount );
}

/**
 * @brief [DelegateTest] `broadcastUntil` 은 결과가 멈춤을 고른 곳에서 서고, 그 사이 자기 구독을 푼 항목은 순회가 끝난 뒤 빠진다
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateBroadcastUntilStopsAndDefersRemove )
{
    sw::MulticastDelegate<int32()> multiDel;
    int32                          thirdCallCount = 0;
    sw::Subscription               subscriptionA;
    subscriptionA                  = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<int32()>, [&]() -> int32
    {
        subscriptionA.reset(); // 순회 중 자기 구독을 푼다
        return -1;
    } ) );
    sw::Subscription subscriptionB = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<int32()>, []() -> int32
    { return 7; } ) );
    sw::Subscription subscriptionC = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<int32()>, [&]() -> int32
    {
        ++thirdCallCount;
        return 9;
    } ) );

    int32      firstCode = -1;
    const bool bStopped  = multiDel.broadcastUntil( [&]( int32 code )
    {
        if ( code == -1 )
            return false;
        firstCode = code;
        return true;
    } );
    SW_EXPECT_TRUE( bStopped );
    SW_EXPECT_EQUAL( 7, firstCode );
    SW_EXPECT_EQUAL( 0, thirdCallCount );
    SW_EXPECT_FALSE( subscriptionA.isActive() );

    int32 resultCount = 0;
    SW_EXPECT_FALSE( multiDel.broadcastUntil( [&]( int32 )
    {
        ++resultCount;
        return false;
    } ) );
    SW_EXPECT_EQUAL( 2, resultCount ); // A 는 빠졌다
    SW_EXPECT_EQUAL( 1, thirdCallCount );
}

/**
 * @brief [DelegateTest] MulticastDelegate 는 진짜로 이동한다 (복사로 떨어지지 않는다)
 * @details 복사 생성자를 `= default` 로 *선언* 하면 암시적 이동 생성자·이동 대입이 생기지 않는다.
 *          그러면 `std::move` 를 써도 구독자 벡터가 통째로 깊은 복사되고,
 *          `is_nothrow_move_constructible` 이 false 다. 옮긴 뒤 원본이 비는지로 확인한다 —
 *          복사로 떨어지면 원본이 그대로 남는다.
 */
SW_TEST_CASE( DelegateTest, MulticastDelegateMovesInsteadOfCopying )
{
    using Multi = sw::MulticastDelegate<void()>;

    static_assert( std::is_nothrow_move_constructible_v<Multi>,
                   "이동 생성자가 없다 — 복사 생성자를 직접 선언하면 암시적 이동이 사라진다" );
    static_assert( std::is_nothrow_move_assignable_v<Multi>, "이동 대입이 없다" );

    int32 callCount = 0;

    Multi                  source;
    const sw::Subscription subscription = source.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&callCount]()
    { ++callCount; } ) );
    SW_REQUIRE_TRUE( source.isBound() );

    Multi moved{ std::move( source ) };
    SW_EXPECT_TRUE_MSG( source.isBound() == false, "이동한 원본이 그대로 남아 있다 — 복사로 떨어졌다" );
    SW_EXPECT_TRUE( moved.isBound() );

    moved.broadcast();
    SW_EXPECT_EQUAL( 1, callCount );

    Multi movedAssign;
    movedAssign = std::move( moved );
    SW_EXPECT_TRUE_MSG( moved.isBound() == false, "이동 대입한 원본이 그대로 남아 있다" );
    movedAssign.broadcast();
    SW_EXPECT_EQUAL( 2, callCount );
}

/**
 * @brief [DelegateTest] 방송 중에 복사해도 사본은 지연 제거에 갇히지 않는다
 * @details `_broadcastDepth` 와 broadcast 중에 미룬 일은 값이 아니라 *그 인스턴스의 호출 스택 상태*다.
 *          복사 생성자가 `= default` 면 그 둘까지 같이 복사된다 — broadcast 중에 복사하면
 *          사본이 깊이 0 이 아닌 채로 태어나, 그 사본에서 `remove` 한 것이 영영 반영되지 않는다
 *          (자기 broadcast 는 1→2→1 로만 오가므로 0 이 안 된다).
 *
 * @note 복사 생성자를 타야 한다. 복사 대입은 받는 쪽의 깊이를 건드리지 않으므로(그 깊이는 지금
 *       그 객체를 방송 중인 호출 스택의 것이다) 이 결함을 드러내지 못한다 — 대입으로 쓰면 변이 검사에서도 통과한다.
 */
SW_TEST_CASE( DelegateTest, CopyMadeDuringBroadcastStartsWithCleanBroadcastState )
{
    using Multi = sw::MulticastDelegate<void()>;

    int32 sourceCount = 0;

    Multi                 source;
    sw::unique_ptr<Multi> pCopy;

    // 방송 도중에 복사 생성자로 사본을 만든다 — 그 순간 원본의 _broadcastDepth 는 1 이다.
    const sw::Subscription subscription = source.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&]()
    {
        ++sourceCount;
        pCopy = sw::make_unique<Multi>( source );
    } ) );

    source.broadcast();
    SW_REQUIRE_TRUE( pCopy != nullptr );
    SW_EXPECT_EQUAL( 1, sourceCount );
    SW_EXPECT_TRUE( pCopy->isBound() );

    // 사본에서 전부 제거한다. 사본의 방송 깊이가 0 이라면 즉시 반영돼야 한다.
    pCopy->removeAll();
    SW_EXPECT_TRUE_MSG( pCopy->isBound() == false,
                        "방송 중에 뜬 사본이 방송 깊이를 물려받아 제거가 지연되고 있다" );

    const int32 beforeBroadcast = sourceCount;
    pCopy->broadcast();
    SW_EXPECT_EQUAL( beforeBroadcast, sourceCount );
}

/**
 * @brief [DelegateTest] 인라인 버퍼(SBO)에 든 람다를 옮겨도 캡처가 새지 않는다 — 옮긴 원본도 파괴된다
 * @details 이동이 새 자리에 이동 생성만 하고 원본을 파괴하지 않으면, 원본의 관리자를 지우므로 그 뒤로 아무도 파괴하지 않는다 — 이동이 사실상
 *          복사인 캡처는 하나씩 샌다(참조 카운트가 내려가지 않는다).
 */
SW_TEST_CASE( DelegateTest, MovingAnInlineLambdaDestroysTheSource )
{
    DelegateLiveCapture::s_liveCount = 0;
    {
        DelegateLiveCapture capture;
        int32               callCount = 0;
        {
            sw::Delegate<void()> first  = SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [capture, &callCount]()
            {
                (void)capture;
                ++callCount;
            } );
            sw::Delegate<void()> second = std::move( first ); // 이동 생성
            sw::Delegate<void()> third;
            third = std::move( second ); // 이동 대입
            third();
            SW_EXPECT_EQUAL( 1, callCount );
            SW_EXPECT_EQUAL( 2, DelegateLiveCapture::s_liveCount ); // 지역 하나 + 델리게이트 안의 하나
        }
        SW_EXPECT_EQUAL( 1, DelegateLiveCapture::s_liveCount );
    }
    SW_EXPECT_EQUAL( 0, DelegateLiveCapture::s_liveCount );
}

/**
 * @brief [DelegateTest] 32 B 함수 객체는 델리게이트 안(인라인 버퍼)에 들고, 옮긴 뒤에도 새 델리게이트 안에서 불린다
 * @details 틱 뒤 큐의 컴포넌트 일(`GameObjectManager::makeComponentPostTickTask`)이 32 B 다. 버퍼가 24 B 이던 때는 그 일이 건마다 힙을 잡았다.
 *          불린 자리가 델리게이트 객체 밖이면 힙에 간 것이다.
 */
SW_TEST_CASE( DelegateTest, ThirtyTwoByteCallableStaysInline )
{
    static_assert( sizeof( FourPointerCallable ) == 32 );
    static_assert( sw::Delegate<void()>::kStoresInline<FourPointerCallable> );

    sw::Delegate<void()> source = SW_DELEGATE_LAMBDA( sw::Delegate<void()>, FourPointerCallable{} );
    sw::Delegate<void()> moved  = std::move( source );
    FourPointerCallable::s_pCalledFrom = nullptr;
    moved();
    const uint8* pBegin  = reinterpret_cast<const uint8*>( &moved );
    const uint8* pCalled = static_cast<const uint8*>( FourPointerCallable::s_pCalledFrom );
    const bool   bInside = pBegin <= pCalled && pCalled < pBegin + sizeof( moved );
    SW_EXPECT_TRUE_MSG( bInside, "32 B 함수 객체가 델리게이트 밖(힙)에서 불렸다 — 인라인 버퍼가 줄었다" );
}

/**
 * @brief [DelegateTest] 델리게이트는 캐시 줄 하나(64 B)를 다 쓰고, 포인터 다섯(64 비트에서 40 B)인 함수 객체까지 안에 둔다
 * @details 버퍼가 포인터 셋 뒤에 있으면 `max_align_t` 가 16 인 곳에서 앞에 패딩이 생겨 버퍼가 32 B 로 줄었다. 그때는 `this` + 글 + 세대 같은 40 B 캡처가 만들 때마다 힙을 잡았다.
 */
SW_TEST_CASE( DelegateTest, FivePointerCallableStaysInlineWithinOneCacheLine )
{
    static_assert( sizeof( sw::Delegate<void()> ) == 64 );
    static_assert( sizeof( FivePointerCallable ) == 5 * sizeof( void* ) );
    static_assert( sw::Delegate<void()>::kStoresInline<FivePointerCallable> );

    const sw::Delegate<void()> source = SW_DELEGATE_LAMBDA( sw::Delegate<void()>, FivePointerCallable{} );
    FivePointerCallable::s_pCalledFrom = nullptr;
    source();
    const uint8* pBegin  = reinterpret_cast<const uint8*>( &source );
    const uint8* pCalled = static_cast<const uint8*>( FivePointerCallable::s_pCalledFrom );
    const bool   bInside = pBegin <= pCalled && pCalled < pBegin + sizeof( source );
    SW_EXPECT_TRUE_MSG( bInside, "40 B 함수 객체가 델리게이트 밖(힙)에서 불렸다 — 인라인 버퍼가 포인터 다섯보다 작아졌다" );
}

/**
 * @brief [DelegateTest] 글 · 목록을 든 상태는 구조체 하나에 두고 멤버 함수로 붙이면 복사 · 이동한 델리게이트도 같은 상태를 부른다
 * @details 람다가 글 · 목록을 값으로 들면 인라인 버퍼를 넘어 컴파일되지 않는다. 바꾼 호출처는 모두 이 꼴이다.
 */
SW_TEST_CASE( DelegateTest, BoundStateStructReplacesLargeCapture )
{
    DelegateBoundState state;
    state._label = "상태";

    const sw::Delegate<void( int32 )> bound  = SW_DELEGATE_METHOD( sw::Delegate<void( int32 )>, &DelegateBoundState::add, &state );
    sw::Delegate<void( int32 )>       copied = bound;
    sw::Delegate<void( int32 )>       moved  = std::move( copied );
    bound( 3 );
    moved( 4 );

    SW_EXPECT_EQUAL( 7, state._sum );
    SW_REQUIRE_EQUAL( size_t{ 2 }, state._listValue.size() );
    SW_EXPECT_EQUAL( 4, state._listValue[1] );
}

/**
 * @brief [DelegateTest] LockedMulticastDelegate 는 등록 순서대로 부르고, 방송 안에서 자기 구독을 풀어도 멈추지 않으며(자기를 기다리지 않는다) 다음 방송에서 빠진다
 */
SW_TEST_CASE( DelegateTest, LockedMulticastReleaseInsideBroadcastDoesNotWaitForItself )
{
    sw::LockedMulticastDelegate<void( int32 )> multiDel;
    sw::vector<int32>                          listCalled;
    sw::Subscription                           subscriptionA;
    subscriptionA                  = multiDel.add( sw::Delegate<void( int32 )>::create( [&]( int32 value )
    {
        listCalled.push_back( value );
        subscriptionA.reset();
    } ) );
    sw::Subscription subscriptionB = multiDel.add( sw::Delegate<void( int32 )>::create( [&]( int32 value )
    { listCalled.push_back( value * 10 ); } ) );
    SW_EXPECT_TRUE( multiDel.isBound() );

    multiDel.broadcast( 1 );
    multiDel.broadcast( 2 );
    SW_EXPECT_EQUAL( size_t{ 3 }, listCalled.size() );
    SW_EXPECT_EQUAL( 1, listCalled[0] );
    SW_EXPECT_EQUAL( 10, listCalled[1] );
    SW_EXPECT_EQUAL( 20, listCalled[2] );

    subscriptionB.reset();
    SW_EXPECT_FALSE( multiDel.isBound() );
}

/**
 * @brief [DelegateTest] 멀티캐스트는 구독할 때의 할당 태그로 구독자를 부른다. 태그 없이 구독했으면 방송한 쪽의 태그를 둔다
 * @details 구독자의 할당이 방송한 쪽의 용도로 세이면 이벤트를 많이 받는 모듈의 메모리가 엔진 줄에 섞인다.
 */
SW_TEST_CASE( DelegateTest, MulticastCallsSubscribersUnderTheirMemoryTag )
{
    using Memory = sw::Memory;
    using sw::MemoryTag;
    using sw::ScopedMemoryTag;
    sw::vector<MemoryTag> listTag;
    const auto            recordTag = [&listTag]()
    { listTag.push_back( Memory::getCurrentMemoryTag() ); };
    const auto expectTags = [&listTag]()
    {
        SW_EXPECT_TRUE( listTag.size() == 2 && listTag[0] == MemoryTag::UI && listTag[1] == MemoryTag::Scene );
        listTag.clear();
    };
    const auto subscribeBoth = [&recordTag]( auto& source, sw::Subscription& outTagged, sw::Subscription& outPlain )
    {
        {
            const ScopedMemoryTag scope{ MemoryTag::UI };
            outTagged = source.add( sw::Delegate<void()>::create( recordTag ) );
        }
        const ScopedMemoryTag scope{ MemoryTag::Unknown };
        outPlain = source.add( sw::Delegate<void()>::create( recordTag ) );
    };

    sw::MulticastDelegate<void()>       multiDel;
    sw::LockedMulticastDelegate<void()> lockedDel;
    sw::Subscription                    arrSubscription[4];
    subscribeBoth( multiDel, arrSubscription[0], arrSubscription[1] );
    subscribeBoth( lockedDel, arrSubscription[2], arrSubscription[3] );

    const ScopedMemoryTag callerTag{ MemoryTag::Scene };
    multiDel.broadcast();
    expectTags();
    sw::MulticastDelegateImplTestAccess::broadcastSnapshot( multiDel );
    expectTags();
    lockedDel.broadcast();
    expectTags();
    SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == MemoryTag::Scene );
}

/**
 * @brief [DelegateTest] LockedMulticastDelegate 의 해제 둘이 한 방송과 겹쳐도 그 방송이 풀린 리스너를 부르지 않는다. 실행 중이 아닌 리스너의 해제는 방송이 끝나기를 기다리지 않는다
 * @details 방송 X 가 첫 리스너에서 멈춘 사이 다른 스레드가 L1 · L2 를 차례로 풀고 주인이 리스너를 파괴한다. X 가 이어 가도 L1 · L2 는 사본에 남은 채 건너뛴다(풀림 표시).
 *          방송 전체를 기다리던 때는 두 해제가 X 가 끝나야 돌아왔고, 그 기다림이 두 출처 사이에서 서로 물렸다(감사 F).
 */
SW_TEST_CASE( DelegateTest, LockedMulticastReleasedListenersAreSkippedByAnEarlierBroadcast )
{
    sw::LockedMulticastDelegate<void( int32 )> multiDel;
    sw::atomic<uint32>                         latch{ 0 }; // 1 이 되면 멈춘 방송이 이어 간다
    sw::atomic<bool>                           bBlocked{ false };
    sw::atomic<bool>                           bFirstAlive{ true };
    sw::atomic<bool>                           bSecondAlive{ true };
    sw::atomic<uint32>                         firstCallCount{ 0 };
    sw::atomic<uint32>                         calledAfterDestroy{ 0 };
    sw::Subscription                           blockingSubscription = multiDel.add( sw::Delegate<void( int32 )>::create( [&]( int32 value )
    {
        if ( value != 1 )
            return;
        bBlocked.store( true );
        while ( latch.load() == 0 )
        {
            sw::Futex::wait( latch, 0u );
        }
    } ) );
    const auto                                 makeListener         = [&calledAfterDestroy]( sw::atomic<bool>& bAlive, sw::atomic<uint32>* pCallCount )
    {
        return sw::Delegate<void( int32 )>::create( [&bAlive, pCallCount, &calledAfterDestroy]( int32 )
        {
            if ( pCallCount != nullptr )
                pCallCount->fetch_add( 1 );
            if ( bAlive.load() == false )
                calledAfterDestroy.fetch_add( 1 );
        } );
    };
    sw::Subscription firstSubscription  = multiDel.add( makeListener( bFirstAlive, &firstCallCount ) );
    sw::Subscription secondSubscription = multiDel.add( makeListener( bSecondAlive, nullptr ) );

    sw::thread broadcastWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&multiDel]()
    { multiDel.broadcast( 1 ); } };
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bBlocked]()
    { return bBlocked.load(); } ) );

    sw::thread releaseWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        firstSubscription.reset();
        bFirstAlive.store( false ); // 해제가 돌아오면 주인이 리스너를 파괴한다
        secondSubscription.reset();
        bSecondAlive.store( false );
    } };
    // L1 · L2 는 실행 중이 아니다 — 두 해제는 X 가 멈춰 있는 동안 돌아온다
    const bool  bReleasedWhileBlocked = sw::test::TestRunner::waitUntil( [&bSecondAlive]()
    { return bSecondAlive.load() == false; } );
    SW_EXPECT_TRUE( bReleasedWhileBlocked );
    SW_EXPECT_EQUAL( 0u, firstCallCount.load() );

    latch.store( 1 );
    sw::Futex::wakeAll( latch );
    broadcastWorker.join();
    releaseWorker.join();
    SW_EXPECT_EQUAL( 0u, calledAfterDestroy.load() );
    SW_EXPECT_EQUAL( 0u, firstCallCount.load() ); // X 가 이어 가도 풀린 L1 을 부르지 않았다

    blockingSubscription.reset();
    SW_EXPECT_FALSE( multiDel.isBound() );
}

/**
 * @brief [DelegateTest] 모두 해제(`removeAll`)가 겹쳐도, 다른 스레드가 부르는 중인 리스너의 구독 해제는 그 리스너가 돌아올 때까지 기다린다. 모두 해제도 기다린다
 * @details 변이: `removeAll` 이 목록 · 구독을 먼저 비우면 구독 해제가 제 리스너를 찾지 못해 바로 돌아오고, 주인이 실행 중인 리스너 밑에서 파괴된다.
 *          "기다렸다" 는 짧은 시한 뒤에 리스너를 풀어 본다(느린 기계에서 결함을 놓칠 수는 있어도 옳은 구현이 지지는 않는다).
 */
SW_TEST_CASE( DelegateTest, LockedMulticastReleaseDuringRemoveAllWaitsForTheRunningListener )
{
    constexpr sw::Duration                     kReturnedEarly = sw::Duration::fromMilliseconds( 200 );
    sw::LockedMulticastDelegate<void( int32 )> multiDel;
    sw::atomic<uint32>                         latch{ 0 }; // 1 이 되면 멈춘 리스너가 이어 간다
    sw::atomic<bool>                           bBlocked{ false };
    sw::atomic<uint32>                         returnedCount{ 0 };
    sw::Subscription                           subscription = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&bBlocked, &latch]( int32 )
    {
        bBlocked.store( true );
        while ( latch.load() == 0 )
        {
            sw::Futex::wait( latch, 0u );
        }
    } ) );
    sw::thread broadcastWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&multiDel]()
    { multiDel.broadcast( 1 ); } };
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bBlocked]()
    { return bBlocked.load(); } ) );

    sw::thread removeWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        multiDel.removeAll();
        returnedCount.fetch_add( 1 );
    } };
    SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&multiDel]()
    { return multiDel.isBound() == false; } ) ); // 모두 해제가 시작됐다
    sw::thread releaseWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        subscription.reset();
        returnedCount.fetch_add( 1 );
    } };
    const bool bReturnedWhileRunning = sw::test::TestRunner::waitUntil( [&returnedCount]()
    { return returnedCount.load() > 0; }, kReturnedEarly );
    SW_EXPECT_FALSE( bReturnedWhileRunning );

    // 기다리는 사이 더한 구독은 모두 해제의 몫이 아니다.
    int32                  addedCallCount = 0;
    const sw::Subscription added          = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&addedCallCount]( int32 )
    { ++addedCallCount; } ) );
    latch.store( 1 );
    sw::Futex::wakeAll( latch );
    broadcastWorker.join();
    removeWorker.join();
    releaseWorker.join();
    SW_EXPECT_FALSE( subscription.isActive() );
    SW_EXPECT_TRUE( added.isActive() );
    SW_EXPECT_TRUE( multiDel.isBound() );
    multiDel.broadcast( 2 );
    SW_EXPECT_EQUAL( 1, addedCallCount );

    multiDel.removeAll(); // 부르는 방송이 없으면 바로 돌아온다
    SW_EXPECT_FALSE( added.isActive() );
    SW_EXPECT_FALSE( multiDel.isBound() );
    multiDel.broadcast( 3 );
    SW_EXPECT_EQUAL( 1, addedCallCount );
}

/**
 * @brief [DelegateTest] 한 LockedMulticastDelegate 의 방송 안에서 다른 출처의 구독을 풀 때, 다른 스레드가 그 리스너를 부르는 중이면 돌아올 때까지 기다린다
 * @details 방송 중 표시가 시그니처마다 하나면 다른 출처의 해제도 기다리지 않아, 해제가 돌아온 뒤에도 리스너가 파괴된 주인 안에서 돈다.
 *          "기다렸다" 는 짧은 시한 뒤에 리스너를 풀어 본다(느린 기계에서 결함을 놓칠 수는 있어도 옳은 구현이 지지는 않는다).
 */
SW_TEST_CASE( DelegateTest, LockedMulticastReleaseInsideAnotherBroadcastWaitsWhileThatListenerRuns )
{
    constexpr sw::Duration                     kReleaseReturnedEarly = sw::Duration::fromMilliseconds( 200 );
    sw::LockedMulticastDelegate<void( int32 )> outer;
    sw::LockedMulticastDelegate<void( int32 )> other;
    sw::atomic<uint32>                         latch{ 0 }; // 1 이 되면 멈춘 리스너가 이어 간다
    sw::atomic<bool>                           bBlocked{ false };
    sw::atomic<bool>                           bListenerAlive{ true };
    sw::atomic<bool>                           bReleaseReturned{ false };
    sw::atomic<uint32>                         calledAfterDestroy{ 0 };
    sw::Subscription                           listenerSubscription = other.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&bBlocked, &latch, &bListenerAlive, &calledAfterDestroy]( int32 )
    {
        bBlocked.store( true );
        while ( latch.load() == 0 )
        {
            sw::Futex::wait( latch, 0u );
        }
        if ( bListenerAlive.load() == false ) // 해제가 먼저 돌아왔다면 파괴된 주인 안이다
            calledAfterDestroy.fetch_add( 1 );
    } ) );
    sw::thread                                broadcastWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&other]()
    { other.broadcast( 1 ); } };
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&bBlocked]()
    { return bBlocked.load(); } ) );

    sw::thread            unblockWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        (void)sw::test::TestRunner::waitUntil( [&bReleaseReturned]()
        { return bReleaseReturned.load(); }, kReleaseReturnedEarly );
        latch.store( 1 );
        sw::Futex::wakeAll( latch );
    } };
    bool                   bWaitedForListener = false;
    const sw::Subscription outerSubscription  = outer.add( sw::Delegate<void( int32 )>::create( [&]( int32 )
    {
        listenerSubscription.reset();
        bWaitedForListener = latch.load() == 1;
        bReleaseReturned.store( true );
        bListenerAlive.store( false ); // 해제가 돌아오면 주인이 리스너를 파괴한다
    } ) );
    outer.broadcast( 0 );
    broadcastWorker.join();
    unblockWorker.join();
    SW_EXPECT_TRUE( bWaitedForListener );
    SW_EXPECT_EQUAL( 0u, calledAfterDestroy.load() );
}

/**
 * @brief [DelegateTest] 두 스레드가 서로의 방송 안에서 상대 출처의 다른 구독을 풀어도 멈추지 않는다(감사 F)
 * @details 스레드 A 는 A 출처를 방송하는 리스너 안에서 B 출처의 구독을, 스레드 B 는 B 출처를 방송하는 리스너 안에서 A 출처의 구독을 푼다. 둘은 서로 리스너 안에
 *          들어온 것을 본 뒤에 푼다. 방송 전체를 기다리던 때는 서로의 방송이 끝나기를 끝없이 기다렸다. 풀린 리스너는 뒤 방송이 부르지 않는다.
 *          지면 두 스레드가 멈춘 채 남으므로 상태를 공유 소유로 두고 스레드를 떼어 낸다(케이스는 시한 안에 실패로 끝난다).
 */
SW_TEST_CASE( DelegateTest, LockedMulticastMutualReleaseInsideEachOthersBroadcastFinishes )
{
    struct Side
    {
        sw::LockedMulticastDelegate<void( int32 )> _delegate;
        sw::Subscription                           _releasingSubscription; ///< 먼저 불리는 리스너 — 상대 출처의 `_victimSubscription` 을 푼다
        sw::Subscription                           _victimSubscription;    ///< 뒤에 불리는 리스너 — 상대가 푼다
        sw::atomic<uint32>                         _victimCallCount{ 0 };
        sw::atomic<bool>                           _bInsideListener{ false };
        sw::atomic<bool>                           _bDone{ false };
    };
    struct MutualState
    {
        Side _sideA;
        Side _sideB;
    };
    const sw::shared_ptr<MutualState> pState       = sw::make_shared<MutualState>();
    const auto                        addListeners = []( Side& own, Side& peer )
    {
        own._releasingSubscription = own._delegate.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&own, &peer]( int32 )
        {
            own._bInsideListener.store( true );
            (void)sw::test::TestRunner::waitUntil( [&peer]()
            { return peer._bInsideListener.load(); } ); // 장벽: 상대도 제 리스너 안에 든 뒤에 푼다
            peer._victimSubscription.reset();
        } ) );
        own._victimSubscription    = own._delegate.add( SW_DELEGATE_LAMBDA( sw::Delegate<void( int32 )>, [&own]( int32 )
        { own._victimCallCount.fetch_add( 1 ); } ) );
    };
    addListeners( pState->_sideA, pState->_sideB );
    addListeners( pState->_sideB, pState->_sideA );

    sw::thread workerA{ sw::ThreadTestAccess::getKey(), "TestWorker", [pState]()
    {
        pState->_sideA._delegate.broadcast( 1 );
        pState->_sideA._bDone.store( true );
    } };
    sw::thread workerB{ sw::ThreadTestAccess::getKey(), "TestWorker", [pState]()
    {
        pState->_sideB._delegate.broadcast( 1 );
        pState->_sideB._bDone.store( true );
    } };
    const bool  bFinished = sw::test::TestRunner::waitUntil( [&pState]()
    { return pState->_sideA._bDone.load() && pState->_sideB._bDone.load(); }, sw::Duration::fromSeconds( 5 ) );
    SW_EXPECT_TRUE_MSG( bFinished, "두 방송이 서로의 구독 해제를 기다리며 멈췄다" );
    if ( bFinished == false )
    {
        workerA.detach();
        workerB.detach();
        return;
    }
    workerA.join();
    workerB.join();

    // 풀린 리스너는 겹친 방송에서 많아야 한 번 불렸고, 뒤 방송에서는 불리지 않는다
    const uint32 victimCallCountA = pState->_sideA._victimCallCount.load();
    const uint32 victimCallCountB = pState->_sideB._victimCallCount.load();
    SW_EXPECT_TRUE( victimCallCountA <= 1u && victimCallCountB <= 1u );
    SW_EXPECT_FALSE( pState->_sideA._victimSubscription.isActive() );
    SW_EXPECT_FALSE( pState->_sideB._victimSubscription.isActive() );
    pState->_sideA._delegate.broadcast( 2 );
    pState->_sideB._delegate.broadcast( 2 );
    SW_EXPECT_EQUAL( victimCallCountA, pState->_sideA._victimCallCount.load() );
    SW_EXPECT_EQUAL( victimCallCountB, pState->_sideB._victimCallCount.load() );
}

/**
 * @brief [DelegateTest] LockedMulticastDelegate 의 방송 사본은 등록을 함께 들 뿐 델리게이트를 복사하지 않고, 해제가 돌아오면 붙잡은 값이 지워져 있다
 * @details 걸기 · 풀기마다 목록을 통째로 복사하던 때는 사본마다 붙잡은 값의 사본이 하나씩 더 살았다(감사 E). 모듈이 내려간 뒤 붙잡은 값이 남으면 그 소멸자가 사라진 코드를 부른다.
 */
SW_TEST_CASE( DelegateTest, LockedMulticastKeepsOneCaptureAndDestroysItOnRelease )
{
    DelegateLiveCapture::s_liveCount = 0;
    {
        sw::LockedMulticastDelegate<void()> multiDel;
        DelegateLiveCapture                 capture;
        int32                               callCount    = 0;
        sw::Subscription                    subscription = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [capture, &callCount]()
        {
            (void)capture;
            ++callCount;
        } ) );
        const sw::Subscription              other        = multiDel.add( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, []() {} ) ); // 목록이 바뀌어 사본을 다시 짓게 한다
        multiDel.broadcast();
        multiDel.broadcast();
        SW_EXPECT_EQUAL( 2, callCount );
        SW_EXPECT_EQUAL( 2, DelegateLiveCapture::s_liveCount ); // 지역 하나 + 등록 하나

        subscription.reset();
        SW_EXPECT_EQUAL( 1, DelegateLiveCapture::s_liveCount );
        multiDel.broadcast();
        SW_EXPECT_EQUAL( 2, callCount );
    }
    SW_EXPECT_EQUAL( 0, DelegateLiveCapture::s_liveCount );
}

// ------------------------------------------------------------------------------
// 2) 구독의 제어 블록 — 출처보다 오래 사는 잠금과 해제 중 대기(감사 C-20)
// ------------------------------------------------------------------------------
/**
 * @brief [DelegateTest] 한 스레드가 구독을 풀고 다른 스레드가 같은 출처를 지우기를 1 만 번 겹쳐도 해제된 메모리를 만지지 않는다
 * @details 구독이 잡는 잠금이 출처 안에 있으면 그 사이 출처가 사라져 해제된 메모리의 잠금을 잡고, 잠금 밖 `releaseSubscription` 이 소멸된 파생을 부른다.
 *          판정은 ASan(`linux-verify` 의 sanitize) — 보통 구성에서는 깨진 힙이 늦게 드러날 수 있다.
 */
SW_TEST_CASE( DelegateTest, SourceDestroyedOnAnotherThreadWhileSubscriptionsReset )
{
    constexpr uint32                        kRoundCount = 10000;
    ReleaseTestState                            testState;
    sw::unique_ptr<TestSubscriptionSource> pSource;
    sw::Subscription                        subscription;
    sw::atomic<uint32>                      startedRound{ 0 };  // 본 스레드가 출처와 구독을 준비한 회차
    sw::atomic<uint32>                      finishedCount{ 0 }; // 두 일꾼이 끝낸 일의 수(회차마다 둘)
    const auto                              runWorker = [&]( const bool bResetsSource )
    {
        for ( uint32 round = 1; round <= kRoundCount; ++round )
        {
            // 막는 대기 — 바쁜 대기(yield)는 ctest 가 GPU 일과 겹친 바쁜 기계에서 회차마다 밀려 1 만 회차가 시한(30 초)을 넘겼다.
            for ( uint32 observed = startedRound.load(); observed != round; observed = startedRound.load() )
            {
                sw::Futex::wait( startedRound, observed );
            }
            if ( bResetsSource )
                pSource.reset();
            else
                subscription.reset();
            finishedCount.fetch_add( 1 );
            sw::Futex::wakeAll( finishedCount );
        }
    };
    sw::thread resetWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", runWorker, false };
    sw::thread destroyWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", runWorker, true };
    for ( uint32 round = 1; round <= kRoundCount; ++round )
    {
        pSource      = sw::make_unique<TestSubscriptionSource>( testState );
        subscription = pSource->issue();
        startedRound.store( round );
        sw::Futex::wakeAll( startedRound );
        for ( uint32 observed = finishedCount.load(); observed != round * 2; observed = finishedCount.load() )
        {
            sw::Futex::wait( finishedCount, observed );
        }
    }
    resetWorker.join();
    destroyWorker.join();
    SW_EXPECT_TRUE( pSource == nullptr );
    SW_EXPECT_FALSE( subscription.isActive() );
    SW_EXPECT_TRUE( testState._releasedCount.load() <= kRoundCount ); // 출처가 먼저 닫힌 회차는 해제를 부르지 않는다
}

/**
 * @brief [DelegateTest] 출처를 닫는 소멸은 다른 스레드에서 진행 중인 해제가 끝날 때까지 돌아오지 않는다
 * @details 해제를 안에서 붙잡아 두고 다른 스레드가 출처를 지운다. 닫기가 기다리지 않으면 소멸이 먼저 끝나고, 해제는 소멸된 파생 안에서 이어진다.
 *          "아직 끝나지 않았다" 는 짧은 시한으로만 볼 수 있다 — 기계가 느리면 결함을 놓칠 수는 있어도 옳은 구현이 지지는 않는다.
 */
SW_TEST_CASE( DelegateTest, SourceCloseWaitsForReleaseInProgress )
{
    constexpr sw::Duration                  kCloseFinishedEarly = sw::Duration::fromMilliseconds( 200 );
    ReleaseTestState                            testState;
    sw::unique_ptr<TestSubscriptionSource> pSource      = sw::make_unique<TestSubscriptionSource>( testState );
    sw::Subscription                        subscription = pSource->issue();
    testState._bReleaseHeld.store( true );

    sw::thread resetWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&subscription]()
    { subscription.reset(); } };
    SW_REQUIRE_TRUE( sw::test::TestRunner::waitUntil( [&testState]()
    { return testState._bEntered.load(); } ) );

    sw::atomic<bool> bCloseStarted{ false };
    sw::atomic<bool> bCloseFinished{ false };
    sw::thread      destroyWorker{ sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
    {
        bCloseStarted.store( true );
        pSource.reset();
        bCloseFinished.store( true );
    } };
    SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&bCloseStarted]()
    { return bCloseStarted.load(); } ) );
    const bool bClosedWhileReleasing = sw::test::TestRunner::waitUntil( [&bCloseFinished]()
    { return bCloseFinished.load(); }, kCloseFinishedEarly );
    SW_EXPECT_FALSE( bClosedWhileReleasing );

    testState._bReleaseHeld.store( false );
    resetWorker.join();
    destroyWorker.join();
    SW_EXPECT_TRUE( bCloseFinished.load() );
    SW_EXPECT_EQUAL( 1u, testState._releasedCount.load() );
}

/**
 * @brief [DelegateTest] 자기 해제 안에서 그 출처를 닫는 스레드는 기다리지 않는다(자기를 기다리면 영영 멈춘다)
 */
SW_TEST_CASE( DelegateTest, SourceClosedInsideItsOwnReleaseDoesNotWait )
{
    ReleaseTestState                            testState;
    sw::unique_ptr<TestSubscriptionSource> pSource = sw::make_unique<TestSubscriptionSource>( testState );
    testState._pSourceToDestroy                         = &pSource;
    sw::Subscription subscription                   = pSource->issue();
    subscription.reset();
    SW_EXPECT_TRUE( pSource == nullptr );
    SW_EXPECT_EQUAL( 1u, testState._releasedCount.load() );
    SW_EXPECT_FALSE( subscription.isActive() );
}

/**
 * @brief [DelegateTest] 자식 역할: 닫기(`closeSubscriptions`)를 빠뜨린 출처를 지운다 — 기반 소멸자가 멈춰야 한다.
 */
SW_TEST_CHILD_ROLE( DelegateTest, OpenSourceChild )
{
    sw::Subscription subscription;
    {
        OpenSubscriptionSource source;
        subscription = source.issue();
    }
    SW_EXPECT_FALSE( subscription.isActive() ); // 여기까지 오면 멈추지 않은 것이다 — 부모가 표지 글이 없어 진다
}

/**
 * @brief [DelegateTest] 래퍼를 거치지 않고 지운 출처는 기반 소멸자가 멈춘다(래퍼 없이 공개 소멸자를 둔 파생은 그 형식을 지우는 첫 테스트에서 드러난다)
 */
SW_TEST_CASE( DelegateTest, SourceLeftOpenAtDestructionIsFatal, ._pTags = "slow", ._timeout = sw::Duration::fromSeconds( 180 ) )
{
    const sw::test::ChildRunResult child = sw::test::ChildRunResult::runChildRole( "DelegateTest.OpenSourceChild", {}, kOpenSourceChildTimeout );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( sw::StringUtil::contains( child._output, "SubscriptionSource destroyed without closeSubscriptions" ), child.getOutputTail() );
}

/**
 * @brief [DelegateTest] 약한 참조는 대상이 사라지면 비고, 참조가 먼저 사라져도 대상은 그대로다
 * @details 엔진 UI 가 소유한 화면이 게임 인스턴스가 소유한 모델을 날 포인터로 들다 모델이 먼저 지워져 죽던 모양을 형식으로 막는다(언리얼 `TWeakObjectPtr`).
 */
SW_TEST_CASE( DelegateTest, WeakRefEmptiesWhenTheTargetIsDestroyed )
{
    sw::WeakRef<WeakRefTarget> reference;
    SW_EXPECT_NULL( reference.get() );
    {
        WeakRefTarget target;
        reference = sw::WeakRef<WeakRefTarget>{ target };
        SW_EXPECT_TRUE( reference.get() == &target );
        SW_EXPECT_EQUAL( 7, reference.get()->_value );

        sw::WeakRef<WeakRefTarget> moved{ std::move( reference ) };
        SW_EXPECT_TRUE( moved.get() == &target );
        SW_EXPECT_NULL( reference.get() ); // NOLINT(bugprone-use-after-move): 옮긴 참조는 빈다
        reference = std::move( moved );
        {
            const sw::WeakRef<WeakRefTarget> shortLived{ target }; // 참조가 먼저 사라진다
        }
        SW_EXPECT_TRUE( reference.get() == &target );
    }
    SW_EXPECT_NULL( reference.get() );
    reference.reset(); // 사라진 출처를 부르지 않아야 한다(ASan 이 잡는다)
}

/**
 * @brief [DelegateTest] DelegateSlot 의 rebind 는 앞 값을 갈아 끼우고 앞 구독을 무효로 만든다 — 앞 구독이 늦게 풀려도 새 값이 남는다. clear 는 칸과 구독을 함께 비운다
 * @details 핫 리로드에서 새 인스턴스가 옛 인스턴스보다 먼저 거는 순서다(ModuleHotReloadManager 의 모듈 창구 · 워커 비우기 칸).
 */
SW_TEST_CASE( DelegateTest, DelegateSlotRebindKeepsTheLaterOwner )
{
    int32                    first  = 1;
    int32                    second = 2;
    sw::DelegateSlot<int32*> slot;
    sw::Subscription         older = slot.bind( &first );
    sw::Subscription         newer = slot.rebind( &second );
    SW_EXPECT_FALSE( older.isActive() );
    SW_EXPECT_TRUE( newer.isActive() );
    older.reset();
    SW_REQUIRE_TRUE( slot.isBound() );
    SW_EXPECT_EQUAL( 2, *slot.get() );

    newer.reset();
    SW_EXPECT_FALSE( slot.isBound() );

    sw::DelegateSlot<sw::Delegate<void()>> callSlot;
    int32                                  callCount    = 0;
    const sw::Subscription                 subscription = callSlot.bind( SW_DELEGATE_LAMBDA( sw::Delegate<void()>, [&callCount]()
    { ++callCount; } ) );
    callSlot.get()();
    callSlot.clear();
    SW_EXPECT_EQUAL( 1, callCount );
    SW_EXPECT_FALSE( callSlot.isBound() );
    SW_EXPECT_FALSE( subscription.isActive() );
}

/**
 * @brief 칸을 옮기면 원본은 빈 칸이 되고 구독은 새 칸을 푼다 — 창구 포인터 칸도 원본에 값이 남지 않는다
 */
SW_TEST_CASE( DelegateTest, MovedDelegateSlotLeavesTheSourceEmpty )
{
    int32                    value = 7;
    sw::DelegateSlot<int32*> source;
    sw::Subscription         subscription = source.bind( &value );
    sw::DelegateSlot<int32*> moved( std::move( source ) );
    SW_EXPECT_FALSE( source.isBound() ); // NOLINT(bugprone-use-after-move): 옮긴 뒤의 원본 상태가 이 테스트가 보려는 것이다
    SW_REQUIRE_TRUE( moved.isBound() );
    SW_EXPECT_EQUAL( 7, *moved.get() );

    sw::DelegateSlot<int32*> assigned;
    assigned = std::move( moved );
    SW_EXPECT_FALSE( moved.isBound() ); // NOLINT(bugprone-use-after-move): 위와 같다
    SW_REQUIRE_TRUE( assigned.isBound() );

    subscription.reset();
    SW_EXPECT_FALSE( assigned.isBound() );
}

SW_TEST_FILE_END()
