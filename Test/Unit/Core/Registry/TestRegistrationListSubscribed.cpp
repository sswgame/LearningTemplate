// RegistrationList — 구독으로 올리기(`subscribe`): 구독이 풀리면 주인의 해제 함수가 그 항목으로 불리고, 거절은 빈 구독이며, 목록이 먼저 사라지면 구독이 무효가 된다.
// 잠금 목록 · 칸(`bind`) · 이름 표(`subscribeEntry`) · 정적 등록자의 구독 꼴도 같은 규칙이다.
#include "pch.h"

#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Registry/RegistrationSlot.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Registry/ScopedChainHead.h"

SW_TEST_FILE_BEGIN( TestRegistrationListSubscribed )

using namespace sw;

namespace
{
    struct SubscribedItem
    {
        int32 _value{ 0 };
    };

    /** @brief 해제 함수에서 빼고 뒷정리 횟수를 세는 주인입니다(레지스트리가 하는 일과 같은 모양). */
    class SubscribedOwner
    {
    public:
        RegistrationList<SubscribedItem> _list{ "Test.SubscribedItem", SW_DELEGATE_METHOD( RegistrationList<SubscribedItem>::ReleaseFunction, &SubscribedOwner::releaseItem, this ) };
        int32                            _releaseCount{ 0 };
        void                             releaseItem( SubscribedItem* pItem )
        {
            if ( _list.remove( pItem ) )
                ++_releaseCount;
        }
    };

    /** @brief 잠금 없는 정적 목록에 오르는 이름 표 줄입니다(`NamedEntryRegistry`). */
    struct SubscribedEntry
    {
        static constexpr const utf8* kEntryKind = "Test subscribed entry";

        const utf8* _pName{ nullptr };

        const utf8* getEntryName() const { return _pName; }
        static SW_DEFINE_REGISTRATION_LIST( getEntries, const SubscribedEntry, "Test.SubscribedEntry" )
    };

    /** @brief 잠금 목록에 오르는 이름 표 줄입니다 — `subscribeEntry` 가 두 목록 꼴에서 같은 호출로 컴파일되는지 본다. */
    struct SubscribedLockedEntry
    {
        static constexpr const utf8* kEntryKind = "Test subscribed locked entry";

        const utf8* _pName{ nullptr };

        const utf8* getEntryName() const { return _pName; }
        static SW_DEFINE_LOCKED_REGISTRATION_LIST( getEntries, const SubscribedLockedEntry, "Test.SubscribedLockedEntry" )
    };

    /** @brief 서브시스템을 찾지 않는 범위입니다(정적 등록자의 attach · detach 인자). */
    struct NoSubsystemScope final : ISubsystemLocator
    {
        void*                    findInScope( uint64 /*typeHash*/ ) const override { return nullptr; }
        const ISubsystemLocator* getParentScope() const override { return nullptr; }
    };
} // namespace

SW_TEST_CASE( RegistrationListTest, SubscriptionReleaseCallsTheOwnerWithTheItem )
{
    SubscribedOwner owner;
    SubscribedItem  first;
    SubscribedItem  second;
    Subscription    firstSubscription  = owner._list.subscribe( &first, "Test item", "First" );
    Subscription    secondSubscription = owner._list.subscribe( &second, "Test item", "Second" );
    SW_EXPECT_TRUE( firstSubscription.isActive() );
    SW_EXPECT_EQUAL( 2u, owner._list.getCount() );
    firstSubscription.reset();
    SW_EXPECT_EQUAL( 1, owner._releaseCount );
    SW_EXPECT_FALSE( owner._list.contains( &first ) );
    SW_EXPECT_TRUE( owner._list.getAt( 0 ) == &second ); // 남은 것의 순서는 그대로
}

SW_TEST_CASE( RegistrationListTest, RejectedSubscribedAddIsAnEmptySubscription )
{
    SubscribedOwner    owner;
    SubscribedItem     item;
    const Subscription subscription = owner._list.subscribe( &item, "Test item" );
    const Subscription again        = owner._list.subscribe( &item, "Test item" ); // 이미 올라 있다 — 먼저 받은 구독이 쥔다
    SW_EXPECT_TRUE( subscription.isActive() );
    SW_EXPECT_FALSE( again.isActive() );
    SW_EXPECT_EQUAL( 1u, owner._list.getCount() );
}

SW_TEST_CASE( RegistrationListTest, ClearInvalidatesSubscriptionsWithoutCallingTheOwner )
{
    SubscribedOwner owner;
    SubscribedItem  item;
    Subscription    subscription = owner._list.subscribe( &item, "Test item" );
    owner._list.clear();
    SW_EXPECT_FALSE( subscription.isActive() );
    subscription.reset();
    SW_EXPECT_EQUAL( 0, owner._releaseCount );
}

/** @brief [RegistrationListTest] 잠금 목록의 구독은 풀리면 그 항목만 빼고, 같은 항목을 다시 올리면 빈 구독이다 */
SW_TEST_CASE( RegistrationListTest, LockedSubscriptionReleaseRemovesTheItem )
{
    LockedRegistrationList<SubscribedItem> list{ "Test.LockedSubscribedItem" };
    SubscribedItem                         first;
    SubscribedItem                         second;
    Subscription                           firstSubscription = list.subscribe( &first, "Test item", "First" );
    const Subscription                     again             = list.subscribe( &first, "Test item", "Again" );
    SW_EXPECT_TRUE( firstSubscription.isActive() );
    SW_EXPECT_FALSE( again.isActive() );
    {
        const Subscription secondSubscription = list.subscribe( &second, "Test item", "Second" );
        SW_EXPECT_TRUE( list.contains( &second ) );
    }
    SW_EXPECT_FALSE( list.contains( &second ) );
    SW_EXPECT_TRUE( list.contains( &first ) );
    firstSubscription.reset();
    SW_EXPECT_FALSE( list.contains( &first ) );
    SW_EXPECT_NULL( list.findByName( "First" ) );
}

/** @brief [RegistrationListTest] 잠금 목록이 겹친 이름을 거절하면 빈 구독이고 먼저 것을 둔다. 목록이 먼저 사라지면 남은 구독은 무효다 */
SW_TEST_CASE( RegistrationListTest, LockedSubscriptionRejectsADuplicateAndOutlivesTheList )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    SubscribedItem first;
    SubscribedItem impostor;
    Subscription   survivor;
    {
        LockedRegistrationList<SubscribedItem> list{ "Test.LockedSubscribedItem" };
        survivor                    = list.subscribe( &first, "Test item", "Name" );
        const Subscription rejected = list.subscribe( &impostor, "Test item", "Name" );
        SW_EXPECT_FALSE( rejected.isActive() );
        SW_EXPECT_TRUE( list.findByName( "Name" ) == &first );
    }
    SW_EXPECT_FALSE( survivor.isActive() );
    survivor.reset();
}

/** @brief [RegistrationListTest] 칸의 `bind` 구독이 풀리면 칸이 비고(원자 사본까지) 세대가 오른다 */
SW_TEST_CASE( RegistrationListTest, SlotBindSubscriptionClearsTheSlot )
{
    RegistrationSlot<SubscribedItem> slot{ "Test.SubscribedSlot" };
    SubscribedItem                   item;
    Subscription                     subscription = slot.bind( &item, "Test slot item" );
    SW_EXPECT_TRUE( subscription.isActive() );
    SW_EXPECT_TRUE( slot.get() == &item );
    const uint32 boundGeneration = slot.getGeneration();
    subscription.reset();
    SW_EXPECT_NULL( slot.get() );
    SW_EXPECT_TRUE( slot.getGeneration() != boundGeneration );
}

/** @brief [RegistrationListTest] 함수 형식 칸(`RegistrationSlot<void( X& )>`)도 `bind` 로 걸고 구독이 풀리면 빈다 — 렌더 진단 · 렌더 설정 덮기 창구가 이 꼴이다 */
SW_TEST_CASE( RegistrationListTest, FunctionSlotBindSubscriptionClearsTheSlot )
{
    struct FunctionItem
    {
        static void fill( int32& inoutValue ) { inoutValue = 7; }
    };
    RegistrationSlot<void( int32& )> slot{ "Test.SubscribedFunctionSlot" };
    Subscription                     subscription = slot.bind( &FunctionItem::fill, "Test slot function" );
    SW_REQUIRE_TRUE( subscription.isActive() );
    SW_REQUIRE_TRUE( slot.get() == &FunctionItem::fill );
    int32 value = 0;
    slot.get()( value );
    SW_EXPECT_EQUAL( 7, value );
    subscription.reset();
    SW_EXPECT_TRUE( slot.get() == nullptr );
}

/** @brief [RegistrationListTest] 칸에 둘째 항목을 `bind` 하면 거절 로그와 빈 구독이고, 먼저 건 항목이 남는다 */
SW_TEST_CASE( RegistrationListTest, SlotBindRejectsASecondItem )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    RegistrationSlot<SubscribedItem> slot{ "Test.SubscribedSlot" };
    SubscribedItem                   first;
    SubscribedItem                   second;
    const Subscription               firstSubscription  = slot.bind( &first, "Test slot item" );
    const Subscription               secondSubscription = slot.bind( &second, "Test slot item" );
    SW_EXPECT_TRUE( firstSubscription.isActive() );
    SW_EXPECT_FALSE( secondSubscription.isActive() );
    SW_EXPECT_TRUE( slot.get() == &first );
}

/** @brief [RegistrationListTest] 실행 중에 지은 줄도 `subscribeEntry` 로 올리고, 구독이 풀리면 빠진다. 잠금 목록 표도 같은 호출이다 */
SW_TEST_CASE( RegistrationListTest, SubscribeEntryRegistersUntilTheSubscriptionEnds )
{
    using Registry       = NamedEntryRegistry<SubscribedEntry>;
    using LockedRegistry = NamedEntryRegistry<SubscribedLockedEntry>;
    const SubscribedEntry       entry{ "runtime entry" };
    const SubscribedLockedEntry lockedEntry{ "runtime locked entry" };
    Subscription                subscription       = Registry::subscribeEntry( &entry );
    Subscription                lockedSubscription = LockedRegistry::subscribeEntry( &lockedEntry );
    SW_EXPECT_TRUE( Registry::find( "runtime entry" ) == &entry );
    SW_EXPECT_TRUE( LockedRegistry::find( "runtime locked entry" ) == &lockedEntry );
    SW_EXPECT_FALSE( Registry::subscribeEntry( &entry ).isActive() ); // 이미 올라 있다. 먼저 받은 구독이 쥔다
    subscription.reset();
    lockedSubscription.reset();
    SW_EXPECT_NULL( Registry::find( "runtime entry" ) );
    SW_EXPECT_NULL( LockedRegistry::find( "runtime locked entry" ) );
}

/** @brief [RegistrationListTest] 이름이 빈 줄은 `subscribeEntry` 가 공용 로그와 함께 거절해 빈 구독이다 */
SW_TEST_CASE( RegistrationListTest, SubscribeEntryRejectsAnEmptyName )
{
    SW_EXPECT_LOG( "Registration.EmptyName" );
    const SubscribedEntry nameless{};
    const Subscription    subscription = NamedEntryRegistry<SubscribedEntry>::subscribeEntry( &nameless );
    SW_EXPECT_FALSE( subscription.isActive() );
    SW_EXPECT_EQUAL( 0u, NamedEntryRegistry<SubscribedEntry>::getCount() );
}

/**
 * @brief [RegistrationListTest] 구독 꼴 정적 등록자는 만들 때(모듈 이미지 밖) 오르고 사라질 때 내린다. 모듈 이미지 안에서 만든 것은 붙일 때 오르고, 떼면 내리고, 다시 붙이면 다시 오른다
 */
SW_TEST_CASE( RegistrationListTest, StaticAutoRegisterSubscriptionHoldsTheRegistration )
{
    using Registry = NamedEntryRegistry<SubscribedEntry>;
    const NoSubsystemScope scope;
    const SubscribedEntry  immediate{ "immediate entry" };
    const SubscribedEntry  deferred{ "deferred entry" };

    RegistrationChain<ModuleObjectAutoRegister>&           chain = ModuleObjectAutoRegister::getChain();
    const test::ScopedChainHead<ModuleObjectAutoRegister> previousHead{ chain }; // 다른 이미지가 단 것은 끝에 되돌린다
    (void)chain.takeAll();
    {
        const StaticAutoRegister<const SubscribedEntry*> immediateAutoRegister{ &immediate, &Registry::subscribeEntry, source_location::current() };
        SW_EXPECT_TRUE( Registry::find( "immediate entry" ) == &immediate );
        SW_EXPECT_TRUE( StaticAutoRegisterSite::findSiteOf( &immediate ).has_value() );

        optional<StaticAutoRegister<const SubscribedEntry*>> deferredAutoRegister;
        {
            const ScopedModuleLibraryLoad imageLoadScope;
            deferredAutoRegister.emplace( &deferred, &Registry::subscribeEntry, source_location::current() );
        }
        SW_EXPECT_TRUE( chain.takeAll() == &*deferredAutoRegister );
        SW_EXPECT_NULL( Registry::find( "deferred entry" ) );
        deferredAutoRegister->attach( scope );
        SW_EXPECT_TRUE( Registry::find( "deferred entry" ) == &deferred );
        deferredAutoRegister->attach( scope ); // 다시 붙여도 하나로 남고 등록을 쥔다
        SW_EXPECT_TRUE( Registry::find( "deferred entry" ) == &deferred );
        deferredAutoRegister->detach( scope );
        SW_EXPECT_NULL( Registry::find( "deferred entry" ) );
        deferredAutoRegister->attach( scope );
        SW_EXPECT_TRUE( Registry::find( "deferred entry" ) == &deferred );
    }
    SW_EXPECT_NULL( Registry::find( "deferred entry" ) );
    SW_EXPECT_NULL( Registry::find( "immediate entry" ) );
}

SW_TEST_FILE_END()
