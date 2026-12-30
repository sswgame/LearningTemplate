/**
 * @file TestSubscriptionTarget.cpp
 * @brief 하나만 받는 `Subscription::Target` — 빈 자리에만 걸기, 이중 등록 단언(덮어쓰지 않음), tryBind 의 말없는 빈 구독, 구독 이동 · 해제, 늦게 풀린 옛 구독이 새 항목을 지우지 않음,
 *        rebind 의 갈아 끼우기, 잠깐 떼어 두기, main 전 상수 초기화.
 *        여럿을 받는 대상은 구독 목록의 칸 번호 — 옮기기 · 가운데 풀기 · 열쇠로 떼기 뒤에도 남은 구독이 제 열쇠로 풀리는지, 목록이 자랄 때 할당 집계를 지나지 않는지를 본다.
 *        할당 계수기(`ScopedAllocationCount`)가 할당 관찰자를 건드리지 않는지도 본다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSubscriptionTarget )

namespace
{

    /** @brief 할당 알림을 세는 관찰자입니다(다른 스레드의 할당도 알림을 받는다). */
    struct SubscriptionTargetTestInternal
    {
        int32 _value{ 0 };

        static void                      onAllocate( const void*, size_t, sw::MemoryTag ) { s_allocateCount.fetch_add( 1 ); }
        static void                      onFree( const void*, sw::MemoryTag ) {}
        static inline sw::atomic<uint32> s_allocateCount{ 0 };
    };

    /** @brief 풀린 구독의 열쇠를 차례로 적는 주인입니다. */
    struct SubscriptionKeyOwner
    {
        sw::vector<uint64>               _listReleasedKey;
        sw::Subscription::Target<uint64> _target{ SW_DELEGATE_METHOD( sw::Subscription::Target<uint64>::ReleaseFunction, &SubscriptionKeyOwner::release, this ) };

        void release( uint64 key ) { _listReleasedKey.push_back( key ); }
    };

    // 정적 대상은 상수 초기화되어야 한다 — 할당기 · 단언이 main 전에 읽는다. 아니면 Clang 이 여기서 멈춘다.
#if defined( __clang__ )
    [[clang::require_constant_initialization]]
#endif
    sw::Subscription::Target<SubscriptionTargetTestInternal, sw::Subscription::Capacity::Single> s_staticTarget{ "StaticTarget" };
} // namespace

/**
 * @brief [SubscriptionTargetTest] 빈 자리에 걸면 읽히고, 구독이 사라지면 자리가 빈다
 */
SW_TEST_CASE( SubscriptionTargetTest, BindThenReleaseOnDestruction )
{
    sw::Subscription::Target<SubscriptionTargetTestInternal, sw::Subscription::Capacity::Single> target;
    SubscriptionTargetTestInternal                                                               observer;
    SW_EXPECT_NULL( target.get() );
    {
        const sw::Subscription registration = target.bind( &observer );
        SW_EXPECT_TRUE( registration.isActive() );
        SW_EXPECT_TRUE( target.get() == &observer );
    }
    SW_EXPECT_NULL( target.get() );
}

/**
 * @brief [SubscriptionTargetTest] 이미 걸린 자리에 bind 하면 단언으로 알리고 앞 값을 덮어쓰지 않는다 · tryBind 는 말없이 빈 구독이다
 */
SW_TEST_CASE( SubscriptionTargetTest, SecondBindDoesNotOverwrite )
{
    sw::Subscription::Target<SubscriptionTargetTestInternal, sw::Subscription::Capacity::Single> target;
    SubscriptionTargetTestInternal                                                               first;
    SubscriptionTargetTestInternal                                                               second;
    const sw::Subscription                                                                       firstRegistration = target.bind( &first );
    SW_REQUIRE_TRUE( firstRegistration.isActive() );

    {
        sw::test::ScopedAssertCapture capture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 이중 등록 단언은 이 테스트가 보려는 대상이다(배포 구성에서도 보고는 남는다)
        const sw::Subscription secondRegistration = target.bind( &second );
        SW_EXPECT_FALSE( secondRegistration.isActive() );
        if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    SW_EXPECT_TRUE( target.get() == &first );

    const sw::Subscription quietRegistration = target.tryBind( &second );
    SW_EXPECT_FALSE( quietRegistration.isActive() );
    SW_EXPECT_TRUE( target.get() == &first );
}

/**
 * @brief [SubscriptionTargetTest] 구독을 옮기면 해제 책임도 옮겨 가고, 이미 풀린 자리를 다른 쪽이 건 뒤 옛 구독을 풀어도 새 값은 남는다
 */
SW_TEST_CASE( SubscriptionTargetTest, MovedAndStaleRegistrationsReleaseOnlyTheirOwnValue )
{
    sw::Subscription::Target<SubscriptionTargetTestInternal, sw::Subscription::Capacity::Single> target;
    SubscriptionTargetTestInternal                                                               first;
    SubscriptionTargetTestInternal                                                               second;

    sw::Subscription registration = target.bind( &first );
    sw::Subscription moved        = std::move( registration );
    SW_EXPECT_FALSE( registration.isActive() ); // NOLINT(bugprone-use-after-move) 옮긴 뒤 빈 구독인지가 계약이다
    SW_EXPECT_TRUE( moved.isActive() );
    registration.reset(); // 빈 구독의 해제는 자리를 건드리지 않는다
    SW_EXPECT_TRUE( target.get() == &first );

    moved.reset();
    SW_EXPECT_NULL( target.get() );

    sw::Subscription secondRegistration = target.bind( &second );
    moved.reset(); // 이미 빈 구독 — 두 번 풀어도 새 값을 지우지 않는다
    SW_EXPECT_TRUE( target.get() == &second );
    SW_EXPECT_FALSE( target.bind( nullptr ).isActive() ); // nullptr 는 빈 구독이고 단언도 아니다
    SW_EXPECT_TRUE( target.get() == &second );
}

/**
 * @brief [SubscriptionTargetTest] 할당 계수기는 관찰자 자리를 쓰지 않는다 — 관찰자가 걸린 동안 계수기를 열고 닫아도 관찰자는 그대로 알림을 받는다
 */
SW_TEST_CASE( SubscriptionTargetTest, AllocationCounterLeavesObserverBound )
{
    using Counter = SubscriptionTargetTestInternal;
    static constexpr sw::Memory::AllocationListener kObserver{ &Counter::onAllocate, &Counter::onFree };
    Counter::s_allocateCount.store( 0 );

    sw::Subscription registration = sw::Memory::registerAllocationListener( &kObserver );
    {
        const sw::test::ScopedAllocationCount counter;
        void*                                 pBlock = sw::Memory::allocate( 64 );
        SW_REQUIRE_NOT_NULL( pBlock );
        sw::Memory::free( pBlock );
        if ( sw::test::ScopedAllocationCount::kCountsAreActive )
            SW_EXPECT_EQUAL( uint64( 1 ), counter.getCount() );
    }
    void* pAfter = sw::Memory::allocate( 64 );
    SW_REQUIRE_NOT_NULL( pAfter );
    sw::Memory::free( pAfter );
    registration.reset();

    if ( sw::test::ScopedAllocationCount::kCountsAreActive )
        SW_EXPECT_TRUE( Counter::s_allocateCount.load() >= 2u ); // 다른 스레드의 할당도 알림을 받으므로 하한만 본다
}

/**
 * @brief [SubscriptionTargetTest] rebind 는 앞 값을 갈아 끼우고, 옛 구독이 늦게 풀려도 새 값을 지우지 않는다(핫 리로드 순서)
 */
SW_TEST_CASE( SubscriptionTargetTest, RebindReplacesAndLateReleaseKeepsTheNewerValue )
{
    static int32                                                        s_first  = 1;
    static int32                                                        s_second = 2;
    sw::Subscription::Target<int32, sw::Subscription::Capacity::Single> target;
    sw::Subscription                                                    oldBinding = target.rebind( &s_first );
    sw::Subscription                                                    newBinding = target.rebind( &s_second );
    oldBinding.reset();
    SW_EXPECT_TRUE( target.get() == &s_second );
    newBinding.reset();
    SW_EXPECT_TRUE( target.get() == nullptr );
    SW_EXPECT_FALSE( target.rebind( nullptr ).isActive() );
}

/**
 * @brief [SubscriptionTargetTest] 같은 항목을 다시 걸면(rebind) 옛 구독은 무효이고, 옛 구독을 늦게 풀어도 다시 건 항목은 남는다
 */
SW_TEST_CASE( SubscriptionTargetTest, RebindingTheSameItemInvalidatesTheOldSubscription )
{
    static int32                                                        s_value = 1;
    sw::Subscription::Target<int32, sw::Subscription::Capacity::Single> target;
    sw::Subscription                                                    oldBinding = target.rebind( &s_value );
    const sw::Subscription                                              newBinding = target.rebind( &s_value );
    SW_EXPECT_FALSE( oldBinding.isActive() );
    oldBinding.reset();
    SW_EXPECT_TRUE( target.get() == &s_value );
    SW_EXPECT_TRUE( newBinding.isActive() );
}

/**
 * @brief [SubscriptionTargetTest] 떼어 둔 동안 자리는 비고 새로 걸 수 있으며, 범위가 끝나면 앞 항목이 돌아온다. 그 사이 앞 구독이 풀렸으면 돌아오지 않는다
 */
SW_TEST_CASE( SubscriptionTargetTest, SuspensionRestoresTheItemOnlyWhileItsSubscriptionLives )
{
    using Target                 = sw::Subscription::Target<const int32, sw::Subscription::Capacity::Single>;
    static constexpr int32 kHost = 1;
    static constexpr int32 kTest = 2;
    Target                 target{ "SuspendedTarget" };
    sw::Subscription       host = target.bind( &kHost );
    {
        const Target::Suspension suspension{ target };
        SW_EXPECT_NULL( target.get() );
        SW_EXPECT_TRUE( host.isActive() );
        const sw::Subscription own = target.bind( &kTest );
        SW_EXPECT_TRUE( target.get() == &kTest );
    }
    SW_EXPECT_TRUE( target.get() == &kHost );
    {
        const Target::Suspension suspension{ target };
        host.reset();
    }
    SW_EXPECT_NULL( target.get() );
    host = target.bind( &kHost ); // 풀린 자리는 다시 빈 자리다
    SW_EXPECT_TRUE( host.isActive() );
}

/**
 * @brief [SubscriptionTargetTest] 대상이 먼저 사라지면 구독이 무효가 되고, 그 뒤의 해제는 사라진 대상을 만지지 않는다
 */
SW_TEST_CASE( SubscriptionTargetTest, TargetDestroyedFirstInvalidatesTheSubscription )
{
    int32            value = 0;
    sw::Subscription subscription;
    {
        sw::Subscription::Target<int32, sw::Subscription::Capacity::Single> target;
        subscription = target.bind( &value );
        SW_EXPECT_TRUE( subscription.isActive() );
    }
    SW_EXPECT_FALSE( subscription.isActive() );
    subscription.reset(); // ASan 이 잡는다
}

/**
 * @brief [SubscriptionTargetTest] 정적 대상도 걸고 풀 수 있고 이름을 안다(상수 초기화는 선언이 컴파일되는 것으로 본다)
 */
SW_TEST_CASE( SubscriptionTargetTest, StaticTargetBindsAndReleases )
{
    SubscriptionTargetTestInternal observer;
    SW_EXPECT_NULL( s_staticTarget.get() );
    {
        const sw::Subscription subscription = s_staticTarget.bind( &observer );
        SW_EXPECT_TRUE( s_staticTarget.get() == &observer );
    }
    SW_EXPECT_NULL( s_staticTarget.get() );
    SW_EXPECT_TRUE( sw::string_view{ s_staticTarget.getName() } == "StaticTarget" );
}

/**
 * @brief [SubscriptionTargetTest] 여럿을 받는 대상의 구독은 옮겨도, 가운데가 먼저 풀리거나 떼여도 저마다 제 열쇠로 한 번씩만 풀린다
 * @details 구독이 목록의 제 칸 번호를 든다. 빠진 칸에 끝의 구독이 옮겨 오고(번호 갱신) 옮긴 구독의 칸은 새 객체를 가리켜야 한다. 어긋나면 남의 구독을 뺀다.
 */
SW_TEST_CASE( SubscriptionTargetTest, MovedAndRemovedSubscriptionsKeepTheirOwnKeys )
{
    SubscriptionKeyOwner owner;
    sw::Subscription     first  = owner._target.makeSubscription( 1 );
    sw::Subscription     second = owner._target.makeSubscription( 2 );
    sw::Subscription     third  = owner._target.makeSubscription( 3 );
    sw::Subscription     fourth = owner._target.makeSubscription( 4 );

    sw::Subscription movedFourth = std::move( fourth ); // 목록의 끝 칸이 새 객체를 가리킨다
    first.reset();                                      // 끝(넷째)이 첫 칸으로 온다
    SW_EXPECT_EQUAL( uint64( 4 ), owner._target.findKey( movedFourth ) );
    owner._target.detach( 2 ); // 해제 함수를 부르지 않고 뗀다
    SW_EXPECT_FALSE( second.isActive() );
    SW_EXPECT_TRUE( third.isActive() );

    third = std::move( movedFourth ); // 셋째를 풀고 넷째의 자리를 받는다
    SW_EXPECT_EQUAL( uint64( 4 ), owner._target.findKey( third ) );
    second.reset(); // 이미 떼였다
    third.reset();
    SW_EXPECT_FALSE( owner._target.hasSubscription() );

    const sw::vector<uint64> listExpected{ 1, 3, 4 };
    SW_EXPECT_TRUE( owner._listReleasedKey == listExpected );
}

/**
 * @brief [SubscriptionTargetTest] 구독 목록이 자라도 `Memory` 로 할당하지 않는다 — 할당 관찰자를 거는 일이 그 관찰자를 부르지 않고, 기준선 뒤에 자란 목록이 종료 누수로 잡히지 않는다
 */
SW_TEST_CASE( SubscriptionTargetTest, GrowingTheSubscriptionListIsNotATrackedAllocation )
{
    constexpr size_t             kSubscriptionCount = 64;
    sw::Subscription             arrSubscription[kSubscriptionCount];
    sw::Subscription::Target<>   target;
    const sw::test::ScopedAllocationCount counter;
    for ( sw::Subscription& subscription : arrSubscription )
    {
        subscription = target.makeSubscription();
    }
    SW_EXPECT_EQUAL( uint64( 0 ), counter.getCount() );
}

SW_TEST_FILE_END()
