// EditorExtensionAutoRegisterTest — 에디터 확장 등록자가 붙일 때 받은 구독을 들고, 떼거나 사라지면 줄을 빼며, 같은 id 로 거절된 등록자가 먼저 오른 줄을 건드리지 않는다.
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/EditorExtensionRegistration.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Registry/ScopedChainHead.h"

namespace sw::editor
{
    /** @struct EditorExtensionAutoRegisterTestAccess @brief `EditorExtensionAutoRegister` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorExtensionAutoRegisterTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) getRegistration( Object& self, Args&&... args )
        {
            return self.getRegistration( std::forward<Args>( args )... );
        }

        template <typename Object, typename... Args>
        static decltype( auto ) isRegistered( Object& self, Args&&... args )
        {
            return self.isRegistered( std::forward<Args>( args )... );
        }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestEditorExtensionRegistration )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorExtensionRegistrationTestInternal
    {
        static constexpr const utf8* kEntryID = "zztest.extensionautoregister";

        // 종류는 그리기 함수 페이지다. 값 섹션이면 떼기 직전 훅(`onDetaching`)이 환경설정 파일에 쓰러 간다.
        using AutoRegister = EditorExtensionAutoRegister<EditorPreferencesRegistration>;
        using Registry  = NamedEntryRegistry<EditorPreferencesRegistration>;

        static void drawPage() {}

        static EditorPreferencesRegistration makeRegistration()
        {
            return EditorPreferencesRegistration{
                { kEntryID, 1000000 },
                "ZzTest/ExtensionAutoRegister",
                &EditorPreferencesPageNone::getType,
                nullptr,
                nullptr,
                nullptr,
                &EditorExtensionRegistrationTestInternal::drawPage,
                SW_TRUE
            };
        }

        /** @brief 등록자는 범위를 보지 않는다. 비어 있는 범위입니다. */
        struct EmptyLocator final : ISubsystemLocator
        {
            void*                    findInScope( const uint64 /*typeHash*/ ) const override { return nullptr; }
            const ISubsystemLocator* getParentScope() const override { return nullptr; }
        };
    };
} // namespace

/** @brief [EditorExtensionAutoRegister] 붙이면 목록에 오르고, 다시 붙여도 줄은 하나이며, 떼면 빠진다. 두 번 떼도 할 일이 없다. */
SW_TEST_CASE( EditorExtensionAutoRegister, AttachHoldsAndDetachReleases )
{
    using Internal = EditorExtensionRegistrationTestInternal;
    const test::ScopedChainHead<ModuleObjectAutoRegister> guard{ ModuleObjectAutoRegister::getChain() }; // 만들 때 사슬에 달린 지역 등록자를 끝에 뺀다
    const Internal::EmptyLocator                       locator;
    Internal::AutoRegister                                autoRegister{ Internal::makeRegistration() };
    SW_EXPECT_FALSE( EditorExtensionAutoRegisterTestAccess::isRegistered( autoRegister ) );

    autoRegister.attach( locator );
    SW_EXPECT_TRUE( EditorExtensionAutoRegisterTestAccess::isRegistered( autoRegister ) );
    SW_EXPECT_TRUE( Internal::Registry::find( Internal::kEntryID ) == &EditorExtensionAutoRegisterTestAccess::getRegistration( autoRegister ) );
    autoRegister.attach( locator );
    SW_EXPECT_TRUE( EditorExtensionAutoRegisterTestAccess::isRegistered( autoRegister ) );
    SW_EXPECT_TRUE( Internal::Registry::find( Internal::kEntryID ) == &EditorExtensionAutoRegisterTestAccess::getRegistration( autoRegister ) );

    const uint32 removalGeneration = Internal::Registry::getRemovalGeneration();
    autoRegister.detach( locator );
    SW_EXPECT_FALSE( EditorExtensionAutoRegisterTestAccess::isRegistered( autoRegister ) );
    SW_EXPECT_NULL( Internal::Registry::find( Internal::kEntryID ) );
    SW_EXPECT_TRUE( Internal::Registry::getRemovalGeneration() != removalGeneration ); // 떼기 안에서 빠져야 그 차례의 ObjectsDetached 알림이 본다
    autoRegister.detach( locator );
    SW_EXPECT_NULL( Internal::Registry::find( Internal::kEntryID ) );
}

/** @brief [EditorExtensionAutoRegister] 같은 id 로 거절된 둘째 등록자는 올라 있지 않고, 그것을 떼도 먼저 오른 줄은 남는다. */
SW_TEST_CASE( EditorExtensionAutoRegister, RefusedDuplicateLeavesFirstEntry )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    using Internal = EditorExtensionRegistrationTestInternal;
    const test::ScopedChainHead<ModuleObjectAutoRegister> guard{ ModuleObjectAutoRegister::getChain() }; // 만들 때 사슬에 달린 지역 등록자를 끝에 뺀다
    const Internal::EmptyLocator                       locator;
    Internal::AutoRegister                                first{ Internal::makeRegistration() };
    Internal::AutoRegister                                second{ Internal::makeRegistration() };

    first.attach( locator );
    second.attach( locator ); // 겹친 id 라 거절된다
    SW_EXPECT_TRUE( EditorExtensionAutoRegisterTestAccess::isRegistered( first ) );
    SW_EXPECT_FALSE( EditorExtensionAutoRegisterTestAccess::isRegistered( second ) );

    second.detach( locator );
    SW_EXPECT_TRUE( Internal::Registry::find( Internal::kEntryID ) == &EditorExtensionAutoRegisterTestAccess::getRegistration( first ) );
    first.detach( locator );
    SW_EXPECT_NULL( Internal::Registry::find( Internal::kEntryID ) );
}

/** @brief [EditorExtensionAutoRegister] 붙은 채 사라지면(모듈 경로 밖의 프로세스 끝) 줄이 목록에서 빠진다. */
SW_TEST_CASE( EditorExtensionAutoRegister, DestroyWhileAttachedRemovesEntry )
{
    using Internal = EditorExtensionRegistrationTestInternal;
    const test::ScopedChainHead<ModuleObjectAutoRegister> guard{ ModuleObjectAutoRegister::getChain() }; // 만들 때 사슬에 달린 지역 등록자를 끝에 뺀다
    const Internal::EmptyLocator                       locator;
    {
        Internal::AutoRegister autoRegister{ Internal::makeRegistration() };
        autoRegister.attach( locator );
        SW_EXPECT_NOT_NULL( Internal::Registry::find( Internal::kEntryID ) );
    }
    SW_EXPECT_NULL( Internal::Registry::find( Internal::kEntryID ) );
}

SW_TEST_FILE_END()
