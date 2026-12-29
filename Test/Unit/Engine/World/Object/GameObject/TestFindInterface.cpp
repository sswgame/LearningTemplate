// FindInterfaceTest — 리플렉션 인터페이스(`REFLECT( Interface )` · `PROPERTY( Interface )`)는 형식의 표에 (이름, 포트 오프셋)으로 오르고, 오브젝트 · 씬 레지스트리가
// 그 표로 포트를 찾는다. 파생은 조상의 표를 물려받고, 같은 인터페이스를 사슬에서 두 번 내보내면 등록이 오류를 남긴다(nogpu, 물리 없음).
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ScopedTestModule.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"

namespace sw
{
    /** @brief 수를 읽는 계약입니다(상태 없음 — 생성 코드가 크기를 vptr 하나로 지킨다). */
    REFLECT( Interface )
    struct ICountSourceTest
    {
        REFLECT_BODY();

        virtual ~ICountSourceTest()     = default;
        virtual uint32 getCount() const = 0;
    };

    /** @brief `ICountSourceTest` 를 주인의 `getCount` 로 넘기는 포트입니다. */
    template <typename TOwner>
    struct CountSourcePort final : ICountSourceTest
    {
        explicit CountSourcePort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        uint32 getCount() const override { return _owner->getCount(); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };

    /** @brief `ICountSourceTest` 를 포트 멤버로 내보냅니다 — 포트는 주인의 `_count` 를 읽는다. */
    REFLECT( HideInMenu )
    struct CountSourceTestComponent : public Component
    {
        REFLECT_BODY();
        uint32                                    _count{ 0 };
        PROPERTY( Interface = ICountSourceTest )
        CountSourcePort<CountSourceTestComponent> _countSourcePort{ *this };

        explicit CountSourceTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief 수를 냅니다(포트가 넘긴다). */
        uint32 getCount() const { return _count; }
    };

    /** @brief 인터페이스를 다시 적지 않고 이어받기만 합니다 — 조상 표가 합쳐져 찾힌다. */
    REFLECT( HideInMenu )
    struct DerivedCountSourceTestComponent : public CountSourceTestComponent
    {
        REFLECT_BODY();
        explicit DerivedCountSourceTestComponent( GameObject& owner )
            : CountSourceTestComponent{ owner }
        {
        }
    };

    /** @brief 인터페이스가 없는 컴포넌트입니다 — 찾기가 건너뛴다. */
    REFLECT( HideInMenu )
    struct PlainInterfaceTestComponent : public Component
    {
        REFLECT_BODY();
        explicit PlainInterfaceTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestFindInterface )

using namespace sw;

/** @brief [FindInterfaceTest] 인터페이스 형식은 상태 없는 계약으로 등록되고, 내보내는 컴포넌트의 표에 포트 오프셋이 오른다 */
SW_TEST_CASE( FindInterfaceTest, InterfaceTypeAndTableAreRegistered )
{
    const TypeInfo* pInterface = ICountSourceTest::StaticType();
    SW_REQUIRE_NOT_NULL( pInterface );
    SW_EXPECT_TRUE( pInterface->hasFlag( TypeDescFlag::Interface ) );
    SW_EXPECT_FALSE( pInterface->canConstruct() );

    const TypeInfo::InterfaceTable& table = CountSourceTestComponent::StaticType()->getInterfaces();
    SW_REQUIRE_EQUAL( 1u, table.size() );
    SW_EXPECT_TRUE( table.begin()->_interfaceName == pInterface->_fullyQualifiedName );
    SW_EXPECT_TRUE( PlainInterfaceTestComponent::StaticType()->getInterfaces().empty() );
    // 포트 멤버는 칸이 아니다 — 직렬화 · 인스펙터에 실리지 않는다
    SW_EXPECT_NULL( CountSourceTestComponent::StaticType()->findProperty( hashed_string( "_countSourcePort" ) ) );
    // 포트는 주인 포인터를 든다 — 복사되면 옛 주인을 가리키므로 형식이 막는다
    static_assert( std::is_copy_constructible_v<CountSourcePort<CountSourceTestComponent>> == false );
}

/** @brief [FindInterfaceTest] 오브젝트는 인터페이스로 포트를 찾고, 포트는 주인 컴포넌트의 값을 읽는다 — 파생은 조상의 표로 찾힌다 */
SW_TEST_CASE( FindInterfaceTest, GameObjectFindsPortsThroughTheChain )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Counter" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_REQUIRE_NOT_NULL( pObject->addComponent<PlainInterfaceTestComponent>() );
    SW_EXPECT_NULL( pObject->findInterface<ICountSourceTest>() ); // 인터페이스가 없는 컴포넌트는 건너뛴다

    CountSourceTestComponent*        pBase    = pObject->addComponent<CountSourceTestComponent>();
    DerivedCountSourceTestComponent* pDerived = pObject->addComponent<DerivedCountSourceTestComponent>();
    SW_REQUIRE_TRUE( pBase != nullptr && pDerived != nullptr );
    pBase->_count    = 3;
    pDerived->_count = 7;

    const ICountSourceTest* pFirst = pObject->findInterface<ICountSourceTest>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_EQUAL( 3u, pFirst->getCount() ); // 컴포넌트 차례로 첫 것

    small_vector<ICountSourceTest*, 4> listSource;
    pObject->findInterfaces<ICountSourceTest>( listSource );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listSource.size() );
    SW_EXPECT_EQUAL( 7u, listSource[1]->getCount() ); // 파생은 조상의 인터페이스 포트로 찾힌다
}

/** @brief [FindInterfaceTest] 씬 레지스트리는 내보낸 인터페이스 칸에 컴포넌트를 저절로 올리고(손 등록 없음), 지우면 내린다 */
SW_TEST_CASE( FindInterfaceTest, RegistryListsInterfacePortsWithoutManualAdd )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Counter" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    CountSourceTestComponent* pSource = pObject->addComponent<CountSourceTestComponent>();
    SW_REQUIRE_NOT_NULL( pSource );
    pSource->_count = 5;

    const ComponentRegistry& registry = manager.getComponentRegistry();
    {
        const ComponentRegistry::InterfaceView<ICountSourceTest> view = registry.getAllInterfaces<ICountSourceTest>();
        SW_REQUIRE_EQUAL( size_t{ 1 }, view.size() );
        SW_EXPECT_EQUAL( 5u, ( *view.begin() )->getCount() );
        SW_EXPECT_TRUE( view.getComponent( 0 ) == pSource );
    }

    SW_REQUIRE_TRUE( pObject->removeComponent( pSource ) );
    SW_EXPECT_TRUE( registry.getAllInterfaces<ICountSourceTest>().empty() );
}

/** @brief [FindInterfaceTest] 사슬에서 같은 인터페이스를 두 번 내보내면 등록이 오류를 남기고, 다른 인터페이스는 기반부터 합쳐진다 */
SW_TEST_CASE( FindInterfaceTest, ExportingTheSameInterfaceTwiceIsReported )
{
    const test::ScopedTestModule scopedModule( "TestInterfaceTable" );
    TypeRegistry&                registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();

    TypeInfo base;
    base._name               = hashed_string( "InterfaceBase" );
    base._fullyQualifiedName = hashed_string( "swtest::InterfaceBase" );
    base._moduleName         = hashed_string( "TestInterfaceTable" );
    base._size               = 16;
    SW_REQUIRE_TRUE( base._ownInterfaces.add( hashed_string( "swtest::IFirst" ), 8 ) );
    TypeRegistryTestAccess::registerClass( registry, base );

    TypeInfo merged            = base;
    merged._name               = hashed_string( "InterfaceMerged" );
    merged._fullyQualifiedName = hashed_string( "swtest::InterfaceMerged" );
    merged._parentFullyQualifiedName          = base._fullyQualifiedName;
    merged._size               = 24;
    merged._ownInterfaces      = {};
    SW_REQUIRE_TRUE( merged._ownInterfaces.add( hashed_string( "swtest::ISecond" ), 16 ) );
    TypeRegistryTestAccess::registerClass( registry, merged );
    const TypeInfo* pMerged = registry.findType( hashed_string( "swtest::InterfaceMerged" ) );
    SW_REQUIRE_NOT_NULL( pMerged );
    const TypeInfo::InterfaceTable& table = pMerged->getInterfaces();
    SW_REQUIRE_EQUAL( 2u, table.size() );
    SW_EXPECT_TRUE( table.begin()->_interfaceName == hashed_string( "swtest::IFirst" ) ); // 기반 먼저
    SW_EXPECT_EQUAL( 16u, table.find( hashed_string( "swtest::ISecond" ) )->_portOffset );
    SW_EXPECT_EQUAL( 1u, pMerged->getInterfaces( TypeInfo::Scope::Own ).size() ); // 자기 표는 기반 것을 뺀다

    TypeInfo twice            = merged;
    twice._name               = hashed_string( "InterfaceTwice" );
    twice._fullyQualifiedName = hashed_string( "swtest::InterfaceTwice" );
    twice._ownInterfaces      = {};
    SW_REQUIRE_TRUE( twice._ownInterfaces.add( hashed_string( "swtest::IFirst" ), 16 ) ); // 기반이 이미 내보낸다
    SW_EXPECT_LOG( "Reflection.InterfaceExportedTwice" );
    TypeRegistryTestAccess::registerClass( registry, twice );
}

SW_TEST_FILE_END()

#include "TestFindInterface.cpp.gen.inl"
