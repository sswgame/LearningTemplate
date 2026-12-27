/**
 * @file TestVulkanOwned.cpp
 * @brief Vulkan 핸들 소유 형식(`VulkanOwned`)이 든 핸들을 한 번만, 정한 순서로 놓는지.
 * @details GPU 없이 본다. 놓는 함수를 기록기로 바꿔 끼운다(`TRelease`). 실제 `vkDestroy*` 짝은 Vulkan 시나리오의 검증 층이 본다.
 */
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanOwned.h"

#include "Framework/TestCaseRegistration.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestVulkanOwned )

using namespace sw;

namespace
{
    struct TestVulkanOwnedInternal
    {
        /** @brief 놓인 핸들 번호를 놓인 순서로 적습니다. 부모 핸들 자리에 이 기록기를 넘깁니다. */
        struct Log
        {
            vector<uint32> _releasedList;
        };
        using Handle = const uint32*; ///< Vulkan 핸들처럼 포인터 꼴이다. 가리키는 값이 번호
        struct Release
        {
            static void destroy( Log* pLog, Handle handle ) { pLog->_releasedList.push_back( *handle ); }
        };
        using Owned = VulkanOwned<Handle, Log*, Release>;
        /** @brief 먼저 만든 것(부모 쪽)을 위에 적은 묶음입니다. */
        struct HandlePair
        {
            Owned _parent;
            Owned _child;
        };

        static constexpr uint32 kParentID = 1;
        static constexpr uint32 kChildID  = 2;
    };

    static_assert( std::is_copy_constructible_v<TestVulkanOwnedInternal::Owned> == false, "VulkanOwned must not be copyable" );
    static_assert( std::is_copy_assignable_v<TestVulkanOwnedInternal::Owned> == false, "VulkanOwned must not be copy-assignable" );
    static_assert( std::is_nothrow_move_constructible_v<TestVulkanOwnedInternal::Owned>, "VulkanOwned must move without throwing (vector growth moves it)" );
} // namespace

/**
 * @brief [VulkanOwnedTest] 든 핸들은 소멸 때 한 번 놓이고, `reset` 뒤의 소멸은 다시 놓지 않는다
 * @details 변이: `reset` 이 핸들을 비우지 않으면 소멸자가 한 번 더 놓아 둘째 개수 단언이 진다.
 */
SW_TEST_CASE( VulkanOwnedTest, ReleasesHeldHandleOnce )
{
    TestVulkanOwnedInternal::Log log;
    {
        TestVulkanOwnedInternal::Owned owned;
        SW_EXPECT_FALSE( owned.isValid() );
        owned.reset(); // 빈 객체는 놓을 것이 없다
        SW_EXPECT_EQUAL( size_t{ 0 }, log._releasedList.size() );

        owned.attach( &log, &TestVulkanOwnedInternal::kParentID );
        SW_EXPECT_TRUE( owned.isValid() );
        SW_EXPECT_TRUE( owned.get() == &TestVulkanOwnedInternal::kParentID );
        owned.reset();
        SW_EXPECT_FALSE( owned.isValid() );
        SW_REQUIRE_EQUAL( size_t{ 1 }, log._releasedList.size() );
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, log._releasedList.size() );
}

/**
 * @brief [VulkanOwnedTest] 이동은 소유를 옮기고, 이동 대입 · `attach` 는 들던 핸들을 먼저 놓는다
 * @details 변이: 이동 생성자가 원본을 비우지 않으면 두 객체가 같은 핸들을 놓아 개수 단언이 진다. 이동 대입이 들던 것을 놓지 않으면 첫 순서 단언이 진다.
 */
SW_TEST_CASE( VulkanOwnedTest, MoveTransfersOwnership )
{
    TestVulkanOwnedInternal::Log log;
    {
        TestVulkanOwnedInternal::Owned source;
        source.attach( &log, &TestVulkanOwnedInternal::kParentID );
        TestVulkanOwnedInternal::Owned moved{ std::move( source ) };
        SW_EXPECT_FALSE( source.isValid() ); // NOLINT(bugprone-use-after-move): 이동 뒤 빈 상태가 계약이다
        SW_EXPECT_TRUE( moved.isValid() );
        SW_EXPECT_EQUAL( size_t{ 0 }, log._releasedList.size() );

        TestVulkanOwnedInternal::Owned target;
        target.attach( &log, &TestVulkanOwnedInternal::kChildID );
        target = std::move( moved );
        SW_REQUIRE_EQUAL( size_t{ 1 }, log._releasedList.size() );
        SW_EXPECT_EQUAL( TestVulkanOwnedInternal::kChildID, log._releasedList[0] );
        SW_EXPECT_TRUE( target.get() == &TestVulkanOwnedInternal::kParentID );

        target.attach( &log, &TestVulkanOwnedInternal::kChildID );
        SW_REQUIRE_EQUAL( size_t{ 2 }, log._releasedList.size() );
        SW_EXPECT_EQUAL( TestVulkanOwnedInternal::kParentID, log._releasedList[1] );
    }
    SW_REQUIRE_EQUAL( size_t{ 3 }, log._releasedList.size() );
    SW_EXPECT_EQUAL( TestVulkanOwnedInternal::kChildID, log._releasedList[2] );
}

/**
 * @brief [VulkanOwnedTest] 묶음은 선언의 역순(자식 먼저)으로 놓이고, `destroyMembers` 뒤에는 비어 있다
 * @details 변이: `destroyMembers` 을 `owner = {}` 로 바꾸면 이동 대입이 선언 순서로 놓아 부모가 먼저 놓이고 순서 단언이 진다.
 */
SW_TEST_CASE( VulkanOwnedTest, MembersReleaseChildBeforeParent )
{
    TestVulkanOwnedInternal::Log    log;
    TestVulkanOwnedInternal::HandlePair owner;
    owner._parent.attach( &log, &TestVulkanOwnedInternal::kParentID );
    owner._child.attach( &log, &TestVulkanOwnedInternal::kChildID );

    VulkanHandleRelease::destroyMembers( owner );
    SW_REQUIRE_EQUAL( size_t{ 2 }, log._releasedList.size() );
    SW_EXPECT_EQUAL( TestVulkanOwnedInternal::kChildID, log._releasedList[0] );
    SW_EXPECT_EQUAL( TestVulkanOwnedInternal::kParentID, log._releasedList[1] );
    SW_EXPECT_FALSE( owner._parent.isValid() );
    SW_EXPECT_FALSE( owner._child.isValid() );

    VulkanHandleRelease::destroyMembers( owner ); // 빈 묶음은 놓을 것이 없다
    SW_EXPECT_EQUAL( size_t{ 2 }, log._releasedList.size() );
}

SW_TEST_FILE_END()
