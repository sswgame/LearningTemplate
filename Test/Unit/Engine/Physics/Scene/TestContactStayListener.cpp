// ContactStayListenerTest — 접촉 유지(Stay)는 올린 듣는 쪽만 받고, 물리 씬은 듣는 오브젝트가 낀 쌍만 유지를 만든다(감사 S-1). 디바이스 없음(nogpu).
// 언리얼 `bNotifyRigidBodyCollision` · Godot `contact_monitor` 처럼 켠 쪽만 알린다 — 유니티처럼 듣는 쪽이 없으면 만들지 않는다.
#include "pch.h"

#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @brief 유지를 듣다가 처음 받을 때 다른 듣는 쪽과 자기를 지우는 테스트 컴포넌트입니다. 구독은 자기가 들고 해제에서 놓는다(`ZoneContactComponent` 와 같은 모양). */
    REFLECT( HideInMenu )
    class StayListenerTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        Component* _pRemoveTarget{ nullptr }; ///< 처음 받은 유지에서 지울 같은 오브젝트의 다른 듣는 쪽
        uint32*    _pStayCount{ nullptr };    ///< 받은 유지 수(테스트 지역 값 — 지운 뒤에도 읽는다)

        void onRegister( GameObjectManager& manager ) override
        {
            Component::onRegister( manager );
            _staySubscription = manager.getSubsystem<ScenePhysicsSubsystem>().registerContactStayListener( *this, ContactStayListener{ &StayListenerTestComponent::receiveStay, nullptr } );
        }
        void onUnregister( GameObjectManager& manager ) override
        {
            _staySubscription.reset();
            Component::onUnregister( manager );
        }

    private:
        static void receiveStay( Component& self, const CollisionInfo& collision )
        {
            (void)collision;
            StayListenerTestComponent& listener = static_cast<StayListenerTestComponent&>( self );
            if ( listener._pStayCount != nullptr )
                ++*listener._pStayCount;
            if ( listener._pRemoveTarget == nullptr )
                return;
            Component* const pTarget = listener._pRemoveTarget;
            listener._pRemoveTarget  = nullptr;
            SW_EXPECT_TRUE( pTarget->getOwner()->removeComponent( pTarget ) );
            SW_EXPECT_TRUE( listener.getOwner()->removeComponent( &listener ) );
        }

    private:
        Subscription _staySubscription;
    };

    /** @brief 안을 보는 테스트 창구입니다(`friend`). */
    struct ScenePhysicsTestAccess
    {
        static uint32 getContactStayListenerCount( const ScenePhysicsSubsystem& physics, uint64 objectID )
        {
            const auto found = physics._mapStayListener.find( objectID );
            return found != physics._mapStayListener.end() ? static_cast<uint32>( found->second.size() ) : 0u;
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestContactStayListener )

using namespace sw;

namespace
{
    struct TestContactStayListenerInternal
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;

        /** @brief 받은 유지 수입니다 — 듣는 함수에 문맥이 컴포넌트뿐이라 테스트 스레드 값에 센다(`thread_local` 은 숨은 싱글턴 규칙의 허용 칸). */
        static thread_local uint32 s_collisionStayCount;

        static void countCollisionStay( Component& self, const CollisionInfo& collision )
        {
            (void)self;
            (void)collision;
            ++s_collisionStayCount;
        }

        /** @brief @p position 에 반 크기 0.5 상자 강체를 둔 오브젝트를 만듭니다. */
        static RigidBodyComponent* addBox( GameObjectManager& manager, const utf8* pName, const float3& position, PhysicsBodyType type )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            if ( pObject == nullptr )
                return nullptr;
            RigidBodyComponent* pBody = pObject->addComponent<RigidBodyComponent>();
            if ( pBody == nullptr )
                return nullptr;
            PhysicsShapeDesc3D box;
            box._type        = PhysicsShapeType3D::Box;
            box._halfExtents = float3{ 0.5f, 0.5f, 0.5f };
            pBody->setShape( box );
            pBody->setBodyType( type );
            pBody->setLocalPosition( position );
            return pBody;
        }

        /** @brief 이번 프레임 3D 이벤트 가운데 바디 @p body 가 낀 유지 수입니다. */
        static uint32 countStay( const ScenePhysicsSubsystem& physics, PhysicsBodyHandle body )
        {
            uint32 count = 0;
            for ( const PhysicsContactEvent3D& event : physics.getFrameEvents3D() )
            {
                const bool bInvolved = event._bodyA == body || event._bodyB == body;
                count += ( bInvolved && event._phase == PhysicsContactPhase::Stay ) ? 1u : 0u;
            }
            return count;
        }
    };

    thread_local uint32 TestContactStayListenerInternal::s_collisionStayCount = 0;
} // namespace

/**
 * @brief [ContactStayListenerTest] 바닥에 놓인 상자 둘 가운데 듣는 쪽을 올린 상자만 유지를 받고, 듣지 않는 상자의 쌍은 유지 이벤트 자체가 없다 — 내리면 멈춘다
 * @details 두 상자는 서로 멀리 떨어진 정적 바닥 위에 닿게 둔다. 시작 · 끝은 듣기와 상관없이 지금처럼 `Component::onCollision*` 으로 간다.
 */
SW_TEST_CASE( ContactStayListenerTest, OnlyListeningObjectGetsStay )
{
    using Internal                 = TestContactStayListenerInternal;
    Internal::s_collisionStayCount = 0;
    GameObjectManager   manager;
    RigidBodyComponent* pFloorA = Internal::addBox( manager, "FloorA", float3{ 0.0f, 0.0f, 0.0f }, PhysicsBodyType::Static );
    RigidBodyComponent* pFloorB = Internal::addBox( manager, "FloorB", float3{ 10.0f, 0.0f, 0.0f }, PhysicsBodyType::Static );
    RigidBodyComponent* pHeard  = Internal::addBox( manager, "Heard", float3{ 0.0f, 0.99f, 0.0f }, PhysicsBodyType::Dynamic );
    RigidBodyComponent* pQuiet  = Internal::addBox( manager, "Quiet", float3{ 10.0f, 0.99f, 0.0f }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pFloorA );
    SW_REQUIRE_NOT_NULL( pFloorB );
    SW_REQUIRE_NOT_NULL( pHeard );
    SW_REQUIRE_NOT_NULL( pQuiet );
    ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    Subscription           stay    = physics.registerContactStayListener( *pHeard, ContactStayListener{ &Internal::countCollisionStay, nullptr } ); // 씬을 만들기 전에 올려도 씬이 받는다
    SW_EXPECT_EQUAL( 1u, ScenePhysicsTestAccess::getContactStayListenerCount( physics, pHeard->getOwner()->getObjectID() ) );
    manager.beginPlay();

    uint32 heardStay = 0;
    uint32 quietStay = 0;
    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        heardStay += Internal::countStay( physics, pHeard->getBodyHandle() );
        quietStay += Internal::countStay( physics, pQuiet->getBodyHandle() );
    }
    SW_REQUIRE_NOT_NULL( physics.findScene3D() );
    SW_EXPECT_TRUE( heardStay > 0 );
    SW_EXPECT_EQUAL( 0u, quietStay );                             // 듣지 않는 쌍은 유지를 만들지 않는다
    SW_EXPECT_EQUAL( heardStay, Internal::s_collisionStayCount ); // 듣는 쪽은 쌍마다 한 번 받는다(바닥은 듣지 않는다)

    stay.reset();
    SW_EXPECT_EQUAL( 0u, ScenePhysicsTestAccess::getContactStayListenerCount( physics, pHeard->getOwner()->getObjectID() ) );
    const uint32 receivedBefore = Internal::s_collisionStayCount;
    uint32       staleStay      = 0;
    for ( uint32 frame = 0; frame < 5; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        staleStay += Internal::countStay( physics, pHeard->getBodyHandle() );
    }
    SW_EXPECT_EQUAL( 0u, staleStay );
    SW_EXPECT_EQUAL( receivedBefore, Internal::s_collisionStayCount );
}

/**
 * @brief [ContactStayListenerTest] 바닥에 놓인 상자가 잠들어도 접촉은 끝나지 않고(유지만 멈춘다), 깨어 떠나면 그때 끝난다
 * @details Jolt 는 바디가 잠들면 그 접촉마다 제거를 알린다 — 예전에는 그것을 끝으로 내 잠든 상자마다 거짓 끝이 났다(유니티 · 언리얼은 잠들어도 끝내지 않는다).
 */
SW_TEST_CASE( ContactStayListenerTest, SleepingBodyKeepsContact )
{
    using Internal = TestContactStayListenerInternal;
    GameObjectManager   manager;
    RigidBodyComponent* pFloor = Internal::addBox( manager, "Floor", float3{ 0.0f, 0.0f, 0.0f }, PhysicsBodyType::Static );
    RigidBodyComponent* pCrate = Internal::addBox( manager, "Crate", float3{ 0.0f, 0.99f, 0.0f }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pFloor );
    SW_REQUIRE_NOT_NULL( pCrate );
    const ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    manager.beginPlay();
    uint32 begin = 0;
    uint32 end   = 0;
    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        for ( const PhysicsContactEvent3D& event : physics.getFrameEvents3D() )
        {
            const bool bCrate = event._bodyA == pCrate->getBodyHandle() || event._bodyB == pCrate->getBodyHandle();
            begin += ( bCrate && event._phase == PhysicsContactPhase::Begin ) ? 1u : 0u;
            end += ( bCrate && event._phase == PhysicsContactPhase::End ) ? 1u : 0u;
        }
    }
    SW_REQUIRE_TRUE( pCrate->isSleeping() ); // 2 초 — 잠드는 데 충분하다
    SW_EXPECT_EQUAL( 1u, begin );
    SW_EXPECT_EQUAL( 0u, end );

    pCrate->setLinearVelocity( float3{ 0.0f, 8.0f, 0.0f } ); // 깨워 위로 던진다
    pCrate->wake();
    for ( uint32 frame = 0; frame < 10; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        for ( const PhysicsContactEvent3D& event : physics.getFrameEvents3D() )
        {
            const bool bCrate = event._bodyA == pCrate->getBodyHandle() || event._bodyB == pCrate->getBodyHandle();
            end += ( bCrate && event._phase == PhysicsContactPhase::End ) ? 1u : 0u;
        }
    }
    SW_EXPECT_EQUAL( 1u, end ); // 떠나면 끝난다
}

/**
 * @brief [ContactStayListenerTest] 유지 처리 안에서 같은 오브젝트의 다른 듣는 쪽과 자기를 지워도, 나눠 주던 사본의 남은 항목은 삭제 대기라 건너뛴다(해체는 파괴 단계)
 * @details 즉시 해체였을 때는 사본에 남은 날 포인터로 `isPendingDestroy` 를 읽었다(해제 후 사용 — ASan 이 잡는다).
 */
SW_TEST_CASE( ContactStayListenerTest, RemovingListenerDuringStayIsDeferred )
{
    using Internal = TestContactStayListenerInternal;
    GameObjectManager   manager;
    RigidBodyComponent* pFloor = Internal::addBox( manager, "Floor", float3{ 0.0f, 0.0f, 0.0f }, PhysicsBodyType::Static );
    RigidBodyComponent* pCrate = Internal::addBox( manager, "Crate", float3{ 0.0f, 0.99f, 0.0f }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pFloor );
    SW_REQUIRE_NOT_NULL( pCrate );
    GameObject* const                pCrateObject = pCrate->getOwner();
    StayListenerTestComponent* const pFirst       = pCrateObject->addComponent<StayListenerTestComponent>();
    StayListenerTestComponent* const pSecond      = pCrateObject->addComponent<StayListenerTestComponent>();
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    uint32 firstStay                      = 0;
    uint32 secondStay                     = 0;
    pFirst->_pStayCount                   = &firstStay;
    pSecond->_pStayCount                  = &secondStay;
    pFirst->_pRemoveTarget                = pSecond; // 먼저 올린 쪽이 사본에서 앞이다
    const ScenePhysicsSubsystem& physics  = manager.getSubsystem<ScenePhysicsSubsystem>();
    const uint64                 objectID = pCrateObject->getObjectID();
    SW_EXPECT_EQUAL( 2u, ScenePhysicsTestAccess::getContactStayListenerCount( physics, objectID ) );
    manager.beginPlay();

    for ( uint32 frame = 0; frame < 30; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_EQUAL( 1u, firstStay );                                                                // 처음 받고 자기를 지웠다
    SW_EXPECT_EQUAL( 0u, secondStay );                                                               // 같은 사본의 뒤 항목은 삭제 대기라 받지 않았다
    SW_EXPECT_EQUAL( 0u, ScenePhysicsTestAccess::getContactStayListenerCount( physics, objectID ) ); // 파괴 단계의 해제가 구독을 놓았다
    SW_EXPECT_EQUAL( size_t{ 1 }, pCrateObject->getComponentCount() );
}

SW_TEST_FILE_END()

#include "TestContactStayListener.cpp.gen.inl"
