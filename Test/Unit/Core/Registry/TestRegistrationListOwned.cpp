// RegistrationList 의 소유 등록 — `addOwnedLogged` 는 겹친 이름을 거절하고, `addOverride` 은 앞 항목을 그림자로 두고 덮는다. 지금 구독이 풀리면 그림자로 돌아가고,
// 그림자 쪽 구독이 먼저 풀리면 그 그림자만 버린다. 값을 보관하는 표(변환기 · UI 명령 · 프로퍼티 그리기)가 이 길 하나를 쓴다.
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRegistrationListOwned )

using namespace sw;

namespace
{
    /** @brief 값을 보관하는 표의 설정입니다(이름이 곧 id, 대소문자 무시). */
    using OwnedList = RegistrationList<int32>;
} // namespace

SW_TEST_CASE( RegistrationListOwnedTest, OverridingItemFallsBackToTheItemItCovered )
{
    OwnedList registry{ "TestOwnedList", RegistrationOrder::Insertion, true, TextCase::IgnoreCase };
    SW_EXPECT_TRUE( registry.addOwnedLogged( make_unique<int32>( 1 ), "Test value", "Percent" ) == RegistrationResult::Added ); // 구독 없는 기본값
    const uint32 generationBefore = registry.getGeneration();
    {
        const Subscription gameOwned = registry.addOverride( make_unique<int32>( 2 ), "Test value", "Percent" );
        SW_REQUIRE_NOT_NULL( registry.findByName( "percent" ) );
        SW_EXPECT_EQUAL( 2, *registry.findByName( "percent" ) );
        SW_EXPECT_TRUE( registry.getGeneration() != generationBefore );
    }
    SW_REQUIRE_NOT_NULL( registry.findByName( "Percent" ) );
    SW_EXPECT_EQUAL( 1, *registry.findByName( "Percent" ) ); // 덮었던 기본으로 돌아왔다
    SW_EXPECT_EQUAL( 1u, registry.getCount() );
}

SW_TEST_CASE( RegistrationListOwnedTest, ReplacedOverrideReleasingLaterKeepsTheNewItem )
{
    OwnedList    registry{ "TestOwnedList", RegistrationOrder::Insertion, true, TextCase::IgnoreCase };
    Subscription oldOwner = registry.addOverride( make_unique<int32>( 10 ), "Test value", "QuitGame" );
    Subscription newOwner = registry.addOverride( make_unique<int32>( 20 ), "Test value", "QuitGame" ); // 핫 리로드의 새 인스턴스가 먼저 건다
    oldOwner.reset();                                                                                      // 옛 인스턴스가 내려간다 — 그림자만 버린다
    SW_REQUIRE_NOT_NULL( registry.findByName( "QuitGame" ) );
    SW_EXPECT_EQUAL( 20, *registry.findByName( "QuitGame" ) );
    newOwner.reset();
    SW_EXPECT_NULL( registry.findByName( "QuitGame" ) ); // 덮은 것이 없던 이름은 거둔다
    SW_EXPECT_EQUAL( 0u, registry.getCount() );
}

SW_TEST_CASE( RegistrationListOwnedTest, NewOverrideReleasingFirstRestoresTheOldOne )
{
    OwnedList    registry{ "TestOwnedList", RegistrationOrder::Insertion, true, TextCase::IgnoreCase };
    Subscription oldOwner = registry.addOverride( make_unique<int32>( 10 ), "Test value", "Seconds" );
    {
        const Subscription newOwner = registry.addOverride( make_unique<int32>( 20 ), "Test value", "Seconds" );
    }
    SW_REQUIRE_NOT_NULL( registry.findByName( "Seconds" ) );
    SW_EXPECT_EQUAL( 10, *registry.findByName( "Seconds" ) );
    oldOwner.reset(); // 돌아온 항목의 구독이 다시 거둔다
    SW_EXPECT_NULL( registry.findByName( "Seconds" ) );
}

SW_TEST_CASE( RegistrationListOwnedTest, EmptyNameIsRejectedWithAnEmptySubscription )
{
    SW_EXPECT_LOG( "Registration.EmptyName" );
    OwnedList          registry{ "TestOwnedList", RegistrationOrder::Insertion, true, TextCase::IgnoreCase };
    const Subscription subscription = registry.addOverride( make_unique<int32>( 1 ), "Test value", string_view{} );
    SW_EXPECT_FALSE( subscription.isActive() );
    SW_EXPECT_EQUAL( 0u, registry.getCount() );
}

/**
 * @brief [RegistrationListOwnedTest] 겹친 이름은 올리지 않고, 소유한 항목을 빼도 남은 것의 등록 순서는 그대로다. 구독으로 올린 항목은 구독이 풀리면 빠진다
 */
SW_TEST_CASE( RegistrationListOwnedTest, OwnedItemsRejectDuplicatesAndRemoveKeepsOrder )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    OwnedList registry{ "TestOwnedList", RegistrationOrder::Insertion, true, TextCase::IgnoreCase };
    SW_EXPECT_TRUE( registry.addOwnedLogged( make_unique<int32>( 1 ), "Test value", "a" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( registry.addOwnedLogged( make_unique<int32>( 2 ), "Test value", "b" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( registry.addOwnedLogged( make_unique<int32>( 3 ), "Test value", "c" ) == RegistrationResult::Added );
    SW_EXPECT_TRUE( registry.addOwnedLogged( make_unique<int32>( 9 ), "Test value", "B" ) == RegistrationResult::DuplicateName );
    SW_REQUIRE_EQUAL( 3u, registry.getCount() );
    SW_REQUIRE_NOT_NULL( registry.findByName( "b" ) );
    SW_EXPECT_EQUAL( 2, *registry.findByName( "b" ) );

    SW_EXPECT_TRUE( registry.remove( registry.findByName( "b" ) ) );
    SW_REQUIRE_EQUAL( 2u, registry.getCount() );
    SW_EXPECT_NULL( registry.findByName( "b" ) );
    SW_EXPECT_EQUAL( 1, *registry.getAt( 0 ) );
    SW_EXPECT_EQUAL( 3, *registry.getAt( 1 ) );

    {
        const Subscription subscription = registry.addOwnedSubscribed( make_unique<int32>( 4 ), "Test value", "b" ); // 빼면 같은 이름을 다시 올릴 수 있다
        SW_EXPECT_TRUE( subscription.isActive() );
        SW_EXPECT_EQUAL( 3u, registry.getCount() );
    }
    SW_EXPECT_NULL( registry.findByName( "b" ) );
    SW_EXPECT_EQUAL( 2u, registry.getCount() );
}

SW_TEST_FILE_END()
