// TriggerOverlapContractTest — 트리거 진입 · 이탈 계약을 실제 물리 씬(Jolt 3D · Box2D 2D)에서 본다(docs/agents/Gameplay.md "트리거 · 물리"). 디바이스 없음(nogpu).
// 안에서 생성 → 진입 한 번, 파괴 · 비활성 → 이탈 한 번, 트리거 끄고 켜기, 순간 이동(지나친 길은 이벤트 없음), 몸 둘인 오브젝트 한 번, 같은 프레임 이탈 먼저, 처리 안 파괴.
// 서버 단위(`Server --test`)에도 그대로 돈다 — 전용 서버도 Engine(물리)을 싣는다.
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Engine/World/Physics/Scene/PhysicsOverlapTrackerTestAccess.h"

namespace sw
{
    /** @brief 테스트가 겹침 칸 열쇠(`GameObjectEvents::OverlapListenKey`)를 받는 곳입니다. */
    struct OverlapTestAccess : private PassKeyAccess<GameObjectEvents::OverlapListenKey>
    {
        static GameObjectEvents::OverlapEvent getOverlapEvent( bool bBegin ) { return GameObjectEvents::getOverlapEvent( makeKey(), bBegin ); }
    };

    /** @brief 겹침 진입 · 이탈을 세고 차례를 남깁니다(파일 머리말). 상대의 트리거 겹침은 세지 않는다(몸만). */
    REFLECT( HideInMenu )
    struct OverlapRecorderTestComponent : public Component
    {
        REFLECT_BODY();
        uint32        _beginCount{ 0 };
        uint32        _endCount{ 0 };
        uint32        _spawnedInsideBeginCount{ 0 };  ///< 그 가운데 상대가 안에서 생긴 진입 수(`OverlapInfo::_bOtherSpawnedInside`)
        uint32        _collisionBeginCount{ 0 };      ///< 막는 접촉 시작 수(바디 쌍마다 — 충격 단위)
        vector<uint8> _listOrder{};                   ///< 'B' · 'E' 와 상대 오브젝트 id 의 낮은 바이트가 번갈아 든다
        bool          _bDestroyOtherOnBegin{ false }; ///< NOLINT(sw-bool-flag): 테스트 칸 — 비트필드는 기본값을 둘 수 없다
        Subscription  _overlapBeginSubscription;
        Subscription  _overlapEndSubscription;
        Subscription  _collisionBeginSubscription;

        explicit OverlapRecorderTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void handleOverlapBegin( const OverlapInfo& overlap )
        {
            if ( overlap._bOtherTrigger == SW_TRUE )
                return;
            ++_beginCount;
            _spawnedInsideBeginCount += overlap._bOtherSpawnedInside == SW_TRUE ? 1u : 0u;
            record( 'B', overlap );
            const bool bOtherInScene = overlap._pOther != nullptr && overlap._pOther->getMutableManager() != nullptr;
            if ( _bDestroyOtherOnBegin && bOtherInScene )
                overlap._pOther->getMutableManager()->destroyGameObject( overlap._pOther );
        }

        void handleOverlapEnd( const OverlapInfo& overlap )
        {
            if ( overlap._bOtherTrigger == SW_TRUE )
                return;
            ++_endCount;
            record( 'E', overlap );
        }

        void handleCollisionBegin( const CollisionInfo& collision )
        {
            (void)collision;
            ++_collisionBeginCount;
        }

    protected:
        void onRegister( GameObjectManager& manager ) override
        {
            Component::onRegister( manager );
            _overlapBeginSubscription   = GameObjectEvents::listen<&OverlapRecorderTestComponent::handleOverlapBegin>( *this, OverlapTestAccess::getOverlapEvent( true ) );
            _overlapEndSubscription     = GameObjectEvents::listen<&OverlapRecorderTestComponent::handleOverlapEnd>( *this, OverlapTestAccess::getOverlapEvent( false ) );
            _collisionBeginSubscription = GameObjectEvents::listen<&OverlapRecorderTestComponent::handleCollisionBegin>( *this, &GameObjectEvents::_collisionBegin );
        }

    private:
        void record( uint8 phase, const OverlapInfo& overlap )
        {
            _listOrder.push_back( phase );
            _listOrder.push_back( overlap._pOther != nullptr ? static_cast<uint8>( overlap._pOther->getObjectID() & 0xFFu ) : uint8{ 0 } );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestTriggerOverlapContract )

using namespace sw;

namespace
{
    struct TriggerOverlapContractTestInternal
    {
        /** @brief 반 크기 2 인 정적 3D 트리거와 기록 컴포넌트를 원점에 둡니다. */
        static OverlapRecorderTestComponent* addTrigger3D( GameObjectManager& manager, RigidBodyComponent** ppOutBody = nullptr )
        {
            GameObject*         pObject = manager.createGameObject( hashed_string( "Trigger" ) );
            RigidBodyComponent* pBody   = pObject->addComponent<RigidBodyComponent>();
            PhysicsShapeDesc3D  box;
            box._type        = PhysicsShapeType3D::Box;
            box._halfExtents = float3{ 2.0f, 2.0f, 2.0f };
            pBody->setShape( box );
            pBody->setBodyType( PhysicsBodyType::Static );
            pBody->setTrigger( true );
            pBody->setLayer( hashed_string( "Trigger" ) );
            if ( ppOutBody != nullptr )
                *ppOutBody = pBody;
            return pObject->addComponent<OverlapRecorderTestComponent>();
        }

        /** @brief 떠 있는(중력 0) 동적 상자 몸 하나를 @p pObject 에 답니다. */
        static RigidBodyComponent* addBody3D( GameObject& object, const float3& position )
        {
            RigidBodyComponent* pBody = test::PhysicsTestBodies::addBox( object, position, float3{ 0.25f, 0.25f, 0.25f }, PhysicsBodyType::Dynamic );
            pBody->setGravityFactor( 0.0f );
            return pBody;
        }

        static GameObject* addVisitor3D( GameObjectManager& manager, const utf8* pName, const float3& position )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            (void)addBody3D( *pObject, position );
            return pObject;
        }

        static OverlapRecorderTestComponent* addTrigger2D( GameObjectManager& manager, RigidBody2DComponent** ppOutBody = nullptr )
        {
            GameObject*           pObject = manager.createGameObject( hashed_string( "Trigger2D" ) );
            RigidBody2DComponent* pBody   = pObject->addComponent<RigidBody2DComponent>();
            PhysicsShapeDesc2D    box;
            box._type        = PhysicsShapeType2D::Box;
            box._halfExtents = float2{ 2.0f, 2.0f };
            pBody->setShape( box );
            pBody->setBodyType( PhysicsBodyType::Static );
            pBody->setTrigger( true );
            if ( ppOutBody != nullptr )
                *ppOutBody = pBody;
            return pObject->addComponent<OverlapRecorderTestComponent>();
        }

        static RigidBody2DComponent* addBody2D( GameObject& object, const float3& position )
        {
            return test::PhysicsTestBodies::addBox2D( object, position, 0.25f, PhysicsBodyType::Dynamic, false );
        }
    };
} // namespace

/** @brief [TriggerOverlapContractTest] 3D: 트리거 안에서 생긴 대상은 진입 한 번(다음 물리 스텝), 안에서 지우면 이탈 한 번 — 언리얼 생성 시 겹침 갱신 · 유니티 함정(파괴에 Exit 없음)을 피한다 */
SW_TEST_CASE( TriggerOverlapContractTest, SpawnInsideAndDestroyInside3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    OverlapRecorderTestComponent* pRecorder = Internal::addTrigger3D( manager );
    SW_REQUIRE_NOT_NULL( pRecorder );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 0u, pRecorder->_beginCount );

    GameObject* pHero = Internal::addVisitor3D( manager, "Hero", float3{ 0.0f, 0.0f, 0.0f } ); // 플레이 중 안에서 생성(로그인 · 스폰)
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 0u, pRecorder->_endCount );
    const ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    SW_EXPECT_EQUAL( 1u, physics.getContacts().getOverlapTracker().getOverlapCount( pHero->getObjectID() ) );

    manager.destroyGameObject( pHero ); // 안에서 파괴(로그아웃 · 죽음)
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 1u, pRecorder->_endCount );
    SW_EXPECT_EQUAL( 0u, physics.getContacts().getOverlapTracker().getOverlapCount( pRecorder->getOwner().getObjectID() ) );
}

/**
 * @brief [TriggerOverlapContractTest] 3D: 안에서 생긴 대상의 진입은 "안에서 생김" 표시를 단다 — 스텝 없는 프레임(높은 프레임률)이 수십 끼어도. 다시 켜짐 · 순간 이동 · 걸어 듦은 달지 않는다
 * @details 나타남을 거르는 볼륨(`TriggerComponent::_bIgnoreSpawnInside`)이 프레임 수 창 대신 이 표시를 본다. 변이: `markBodyCreated` 를 빼면 첫 단언이, 첫 바디만 거르는 검사를 빼면 다시 켜짐 단언이 진다.
 */
SW_TEST_CASE( TriggerOverlapContractTest, SpawnedInsideMarkSurvivesFramesWithoutSteps3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    OverlapRecorderTestComponent* pRecorder = Internal::addTrigger3D( manager );
    SW_REQUIRE_NOT_NULL( pRecorder );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,3 );

    GameObject*                  pHero      = Internal::addVisitor3D( manager, "Hero", float3{ 0.0f, 0.0f, 0.0f } );
    const ScenePhysicsSubsystem& physics    = manager.getSubsystem<ScenePhysicsSubsystem>();
    const uint64                 stepStart  = physics.getStepClock().getStepCount();
    uint32                       frameCount = 0;
    // 프레임이 고정 스텝보다 훨씬 짧다 — 첫 스텝까지 수십 프레임이 지난다(예전 8 프레임 창은 여기서 걸어 든 것으로 쳤다).
    while ( physics.getStepClock().getStepCount() == stepStart && frameCount < 1000 )
    {
        manager.update( GameSeconds{ test::PhysicsTestBodies::kFrame / 64.0f } );
        ++frameCount;
    }
    SW_REQUIRE_TRUE( frameCount > 8 );
    test::PhysicsTestBodies::runFrames( manager,2 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 1u, pRecorder->_spawnedInsideBeginCount );

    pHero->setActive( false ); // 다시 켜짐 — 바디를 다시 짓지만 첫 바디가 아니다
    test::PhysicsTestBodies::runFrames( manager,3 );
    pHero->setActive( true );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 2u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 1u, pRecorder->_spawnedInsideBeginCount );

    RigidBodyComponent* pBody = pHero->getComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    pBody->setLocalPosition( float3{ 10.0f, 0.0f, 0.0f } );
    test::PhysicsTestBodies::runFrames( manager,3 );
    pBody->setLocalPosition( float3{ 0.0f, 0.0f, 0.0f } ); // 순간 이동으로 안에 든다
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 3u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 1u, pRecorder->_spawnedInsideBeginCount );

    GameObject* pWalker = Internal::addVisitor3D( manager, "Walker", float3{ 10.0f, 0.0f, 0.0f } ); // 밖에서 생겨 나중에 든다
    test::PhysicsTestBodies::runFrames( manager,3 );
    RigidBodyComponent* pWalkerBody = pWalker->getComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pWalkerBody );
    pWalkerBody->setLocalPosition( float3{ 0.5f, 0.0f, 0.0f } );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 4u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 1u, pRecorder->_spawnedInsideBeginCount );
}

/** @brief [TriggerOverlapContractTest] 3D: 대상을 끄면 이탈, 다시 켜면 진입. 트리거를 끄면 안의 대상이 이탈, 다시 켜면 진입 — 한 번씩 */
SW_TEST_CASE( TriggerOverlapContractTest, DeactivateAndToggleTrigger3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    RigidBodyComponent*           pTriggerBody = nullptr;
    OverlapRecorderTestComponent* pRecorder    = Internal::addTrigger3D( manager, &pTriggerBody );
    GameObject*                   pHero        = Internal::addVisitor3D( manager, "Hero", float3{ 0.5f, 0.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pRecorder );
    SW_REQUIRE_NOT_NULL( pTriggerBody );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_REQUIRE_EQUAL( 1u, pRecorder->_beginCount );

    pHero->setActive( false );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_endCount );
    pHero->setActive( true );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 2u, pRecorder->_beginCount );

    pTriggerBody->setActive( false ); // 트리거 콜리전 끔 — 기록 컴포넌트는 켜진 채 이탈을 받는다
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 2u, pRecorder->_endCount );
    pTriggerBody->setActive( true );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 3u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 2u, pRecorder->_endCount );
}

/** @brief [TriggerOverlapContractTest] 3D: 순간 이동으로 트리거를 건너뛰면 아무 이벤트도 없다(언리얼 Teleport · 유니티와 같다). 안으로 옮기면 진입, 밖으로 옮기면 이탈 */
SW_TEST_CASE( TriggerOverlapContractTest, TeleportAcrossAndInto3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    OverlapRecorderTestComponent* pRecorder = Internal::addTrigger3D( manager );
    GameObject*                   pHero     = Internal::addVisitor3D( manager, "Hero", float3{ -10.0f, 0.0f, 0.0f } );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,2 );
    RigidBodyComponent* pBody = pHero->getComponent<RigidBodyComponent>();
    SW_REQUIRE_NOT_NULL( pBody );
    pBody->setLocalPosition( float3{ 10.0f, 0.0f, 0.0f } );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 0u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 0u, pRecorder->_endCount );
    pBody->setLocalPosition( float3{ 0.0f, 0.0f, 0.0f } );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_beginCount );
    pBody->setLocalPosition( float3{ 10.0f, 0.0f, 0.0f } );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_endCount );
}

/** @brief [TriggerOverlapContractTest] 3D: 몸이 둘인 오브젝트는 진입 한 번, 몸 하나를 떼어도 이탈 없음, 오브젝트를 지우면 이탈 한 번 */
SW_TEST_CASE( TriggerOverlapContractTest, TwoBodiesCountOnce3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    OverlapRecorderTestComponent* pRecorder = Internal::addTrigger3D( manager );
    GameObject*                   pCart     = manager.createGameObject( hashed_string( "Cart" ) );
    RigidBodyComponent*           pFront    = Internal::addBody3D( *pCart, float3{ 0.75f, 0.0f, 0.0f } );
    RigidBodyComponent*           pBack     = Internal::addBody3D( *pCart, float3{ -1.5f, 0.0f, 0.0f } ); // 둘째 씬 컴포넌트는 primary 에 붙는다 — 월드 x = -0.75
    SW_REQUIRE_NOT_NULL( pFront );
    SW_REQUIRE_NOT_NULL( pBack );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,3 );
    const ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    SW_EXPECT_EQUAL( 2u, PhysicsOverlapTrackerTestAccess::getBodyPairCount( physics.getContacts().getOverlapTracker(), pCart->getObjectID(), pRecorder->getOwner().getObjectID() ) );
    SW_EXPECT_EQUAL( 1u, pRecorder->_beginCount );

    pBack->setActive( false ); // 몸 하나가 빠진다 — 오브젝트는 아직 안이다
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 0u, pRecorder->_endCount );
    manager.destroyGameObject( pCart );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 1u, pRecorder->_endCount );
}

/** @brief [TriggerOverlapContractTest] 3D: 같은 프레임에 한 대상이 나가고 다른 대상이 들면 이탈이 먼저 온다 */
SW_TEST_CASE( TriggerOverlapContractTest, ExitBeforeEnterInOneFrame3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    OverlapRecorderTestComponent* pRecorder = Internal::addTrigger3D( manager );
    GameObject*                   pHero     = Internal::addVisitor3D( manager, "Hero", float3{ 0.0f, 0.0f, 0.0f } );
    GameObject*                   pCrate    = Internal::addVisitor3D( manager, "Crate", float3{ 10.0f, 0.0f, 0.0f } );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_REQUIRE_EQUAL( 1u, pRecorder->_beginCount );
    pHero->getComponent<RigidBodyComponent>()->setLocalPosition( float3{ -10.0f, 0.0f, 0.0f } );
    pCrate->getComponent<RigidBodyComponent>()->setLocalPosition( float3{ 0.0f, 0.0f, 0.0f } );
    manager.update( GameSeconds{ test::PhysicsTestBodies::kFrame } ); // 한 프레임 — 둘이 같은 스텝에 바뀐다
    test::PhysicsTestBodies::runFrames( manager,2 );
    SW_REQUIRE_EQUAL( 6u, static_cast<uint32>( pRecorder->_listOrder.size() ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 'E' ), pRecorder->_listOrder[2] );
    SW_EXPECT_EQUAL( static_cast<uint8>( pHero->getObjectID() & 0xFFu ), pRecorder->_listOrder[3] );
    SW_EXPECT_EQUAL( static_cast<uint8>( 'B' ), pRecorder->_listOrder[4] );
    SW_EXPECT_EQUAL( static_cast<uint8>( pCrate->getObjectID() & 0xFFu ), pRecorder->_listOrder[5] );
}

/** @brief [TriggerOverlapContractTest] 3D: 진입 처리 안에서 상대를 지워도 안전하고, 그 대상의 이탈은 다음 프레임에 한 번 온다(상대는 이미 없다) */
SW_TEST_CASE( TriggerOverlapContractTest, DestroyInsideCallback3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    OverlapRecorderTestComponent* pRecorder = Internal::addTrigger3D( manager );
    pRecorder->_bDestroyOtherOnBegin        = true;
    (void)Internal::addVisitor3D( manager, "Coin", float3{ 0.0f, 0.0f, 0.0f } );
    (void)Internal::addVisitor3D( manager, "Gem", float3{ 1.0f, 1.0f, 0.0f } );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,5 );
    SW_EXPECT_EQUAL( 2u, pRecorder->_beginCount );
    SW_EXPECT_EQUAL( 2u, pRecorder->_endCount );
    SW_EXPECT_EQUAL( 0u, manager.getSubsystem<ScenePhysicsSubsystem>().getContacts().getOverlapTracker().getOverlapCount( pRecorder->getOwner().getObjectID() ) );
}

/** @brief [TriggerOverlapContractTest] 2D(Box2D 센서): 안에서 생성 → 진입 한 번, 몸 둘 → 한 번, 끄면 이탈, 파괴 → 이탈 한 번 */
SW_TEST_CASE( TriggerOverlapContractTest, SpawnToggleAndDestroy2D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager             manager;
    OverlapRecorderTestComponent* pRecorder = Internal::addTrigger2D( manager );
    SW_REQUIRE_NOT_NULL( pRecorder );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,2 );
    GameObject* pCart = manager.createGameObject( hashed_string( "Cart2D" ) );
    (void)Internal::addBody2D( *pCart, float3{ 0.75f, 0.0f, 0.0f } );
    RigidBody2DComponent* pBack = Internal::addBody2D( *pCart, float3{ -1.5f, 0.0f, 0.0f } ); // primary 에 붙는다 — 월드 x = -0.75
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_beginCount );

    pBack->setActive( false );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 0u, pRecorder->_endCount );
    pCart->setActive( false );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 1u, pRecorder->_endCount );
    pCart->setActive( true );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 2u, pRecorder->_beginCount );
    manager.destroyGameObject( pCart );
    test::PhysicsTestBodies::runFrames( manager,3 );
    SW_EXPECT_EQUAL( 2u, pRecorder->_endCount );
}

/**
 * @brief [TriggerOverlapContractTest] 막는 접촉은 바디 쌍마다다 — 몸이 둘인 오브젝트가 바닥에 떨어지면 바닥은 접촉 시작을 둘 받는다(충격 단위: 조각마다 피해 · 소리)
 * @details 겹침(있음 · 없음)은 오브젝트 쌍으로 모으지만 접촉은 부딪힌 바디마다의 충격이라 모으지 않는다(언리얼 OnComponentHit · 유니티 콜라이더 쌍과 같다).
 */
SW_TEST_CASE( TriggerOverlapContractTest, CollisionStaysPerBodyPair3D )
{
    using Internal = TriggerOverlapContractTestInternal;
    GameObjectManager   manager;
    GameObject*         pFloor = manager.createGameObject( hashed_string( "Floor" ) );
    RigidBodyComponent* pBody  = pFloor->addComponent<RigidBodyComponent>();
    PhysicsShapeDesc3D  box;
    box._type        = PhysicsShapeType3D::Box;
    box._halfExtents = float3{ 10.0f, 0.5f, 10.0f };
    pBody->setShape( box );
    pBody->setBodyType( PhysicsBodyType::Static );
    pBody->setLocalPosition( float3{ 0.0f, -0.5f, 0.0f } );
    OverlapRecorderTestComponent* pRecorder = pFloor->addComponent<OverlapRecorderTestComponent>();
    GameObject*                   pCart     = manager.createGameObject( hashed_string( "Cart" ) );
    RigidBodyComponent*           pFront    = Internal::addBody3D( *pCart, float3{ 1.0f, 0.5f, 0.0f } );
    RigidBodyComponent*           pBack     = Internal::addBody3D( *pCart, float3{ -2.0f, 0.0f, 0.0f } ); // primary 에 붙는다 — 월드 x = -1
    SW_REQUIRE_NOT_NULL( pRecorder );
    pFront->setGravityFactor( 1.0f );
    pBack->setGravityFactor( 1.0f );
    manager.beginPlay();
    test::PhysicsTestBodies::runFrames( manager,60 );
    SW_EXPECT_EQUAL( 2u, pRecorder->_collisionBeginCount );
    SW_EXPECT_EQUAL( 0u, pRecorder->_beginCount );
}

SW_TEST_FILE_END()

#include "TestTriggerOverlapContract.cpp.gen.inl"
