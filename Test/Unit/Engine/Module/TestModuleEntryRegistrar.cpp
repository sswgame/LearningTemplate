#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Module/ModuleEntryRegistrar.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModuleEntryRegistrar )

using namespace sw;

namespace
{
    struct ModuleEntryRegistrarTestUtil
    {
        /** @brief 등록을 소유하는 구독을 돌려주는(`subscribeEntry`) 레지스트리입니다. */
        struct FakeSubscriptionRegistry
        {
            RegistrationList<const int32> _list{ "Test.ModuleEntrySubscribed" };

            [[nodiscard]] Subscription subscribeEntry( const int32* pEntry ) { return _list.addSubscribed( pEntry, "Test module entry" ); }
        };

        /** @brief 레지스트리를 찾아 주는 범위입니다. */
        struct FakeLocator final : ISubsystemLocator
        {
            FakeSubscriptionRegistry* _pSubscriptionRegistry{ nullptr };

            void* findInScope( const uint64 typeHash ) const override { return typeHash == Hash::computeTypeKey<FakeSubscriptionRegistry>() ? _pSubscriptionRegistry : nullptr; }
            const ISubsystemLocator* getParentScope() const override { return nullptr; }
        };

        /** @brief 만들 때 링크 목록에 달린 지역 등록자를 목록에서 다시 빼, 스택 객체가 목록에 남지 않게 합니다. */
        struct HeadGuard
        {
            RegistrationChain<ModuleObjectRegistrar>& _chain{ ModuleObjectRegistrar::getChain() };
            ModuleObjectRegistrar*                    _pSaved{ _chain.getHead() };

            ~HeadGuard() { _chain.resetHead( _pSaved ); }
        };
    };
} // namespace

/** @brief [ModuleEntryRegistrar] 거절된 등록자(같은 줄의 둘째)는 빈 구독을 들어, 떼어도 먼저 오른 등록자의 줄을 빼지 않는다. */
SW_TEST_CASE( ModuleEntryRegistrar, DetachOfRefusedRegistrarKeepsTheFirstEntry )
{
    using Util = ModuleEntryRegistrarTestUtil;
    Util::HeadGuard                guard;
    Util::FakeSubscriptionRegistry registry;
    Util::FakeLocator              locator;
    locator._pSubscriptionRegistry = &registry;
    const int32 entry              = 0;

    ModuleEntryRegistrar<Util::FakeSubscriptionRegistry, const int32*> first{ &entry };
    ModuleEntryRegistrar<Util::FakeSubscriptionRegistry, const int32*> second{ &entry };
    first.attach( locator );
    second.attach( locator );
    second.detach( locator );
    SW_EXPECT_TRUE( registry._list.contains( &entry ) );
    first.detach( locator );
    SW_EXPECT_FALSE( registry._list.contains( &entry ) );
}

/** @brief [ModuleEntryRegistrar] 붙일 때 받은 구독을 들고, 다시 붙여도 하나로 남으며, 떼면 놓는다. 두 번 떼어도 같다. */
SW_TEST_CASE( ModuleEntryRegistrar, SubscriptionRegistryHoldsTheSubscription )
{
    using Util = ModuleEntryRegistrarTestUtil;
    Util::HeadGuard                guard;
    Util::FakeSubscriptionRegistry registry;
    Util::FakeLocator              locator;
    locator._pSubscriptionRegistry = &registry;
    const int32 entry              = 0;

    ModuleEntryRegistrar<Util::FakeSubscriptionRegistry, const int32*> registrar{ &entry };
    registrar.attach( locator );
    SW_EXPECT_TRUE( registry._list.contains( &entry ) );
    registrar.attach( locator );
    SW_EXPECT_EQUAL( 1u, registry._list.getCount() );
    SW_EXPECT_TRUE( registry._list.contains( &entry ) );
    registrar.detach( locator );
    SW_EXPECT_FALSE( registry._list.contains( &entry ) );
    registrar.detach( locator );
    SW_EXPECT_EQUAL( 0u, registry._list.getCount() );
}

SW_TEST_FILE_END()
