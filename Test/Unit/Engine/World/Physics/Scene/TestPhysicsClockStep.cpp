// PhysicsClockStepTest — 세계보다 빠른 객체 시계의 바디 · 캐릭터가 받는 나눈 고정 걸음: 흐르는 쪽은 1 배속 N 프레임과 같고, 서 있는 쪽은 그 걸음이 없던 것과 같다.
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

namespace sw
{
    /** @brief 틱마다 `_pTarget` 에 `_force` 를 거는 컴포넌트입니다(물리 프레임마다 쌓는 입력). */
    REFLECT( HideInMenu )
    class ClockStepDriverTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        RigidBodyComponent* _pTarget{ nullptr };
        float3              _force{};

        explicit ClockStepDriverTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& /*context*/ ) override
        {
            if ( _pTarget != nullptr )
                _pTarget->addForce( _force );
        }
    };

    /** @brief 겹침 칸을 듣는 열쇠를 여는 테스트 창구입니다. */
    struct ClockStepOverlapAccess : private PassKeyAccess<GameObjectEvents::OverlapListenKey>
    {
        static GameObjectEvents::OverlapEvent getOverlapEvent( bool bBegin ) { return GameObjectEvents::getOverlapEvent( makeKey(), bBegin ); }
    };

    /** @brief 트리거에 붙어 진입 · 이탈 때 `_pWalker` 가 어디였는지 적는 컴포넌트입니다. */
    REFLECT( HideInMenu )
    class ClockStepTriggerRecorderTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        const CharacterControllerComponent* _pWalker{ nullptr };
        vector<float32>                     _listBeginX{};
        vector<float32>                     _listEndX{};

        explicit ClockStepTriggerRecorderTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void handleOverlapBegin( const OverlapInfo& /*overlap*/ ) { record( _listBeginX ); }
        void handleOverlapEnd( const OverlapInfo& /*overlap*/ ) { record( _listEndX ); }

    protected:
        void onRegister( GameObjectManager& manager ) override
        {
            Component::onRegister( manager );
            _beginSubscription = GameObjectEvents::listen<&ClockStepTriggerRecorderTestComponent::handleOverlapBegin>( *this, ClockStepOverlapAccess::getOverlapEvent( true ) );
            _endSubscription   = GameObjectEvents::listen<&ClockStepTriggerRecorderTestComponent::handleOverlapEnd>( *this, ClockStepOverlapAccess::getOverlapEvent( false ) );
        }

    private:
        void record( vector<float32>& outListX )
        {
            if ( _pWalker != nullptr )
                outListX.push_back( _pWalker->getSimulatedPosition()._x );
        }

    private:
        Subscription _beginSubscription;
        Subscription _endSubscription;
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestPhysicsClockStep )

using namespace sw;

namespace
{
    /** @brief `ScenePhysicsSubsystem::writeSimulationState` 의 바이트 배치입니다(틀린 키를 만들 때 쓴다). */
    struct PhysicsSimulationStateLayout
    {
        float32         _accumulator{ 0.0f };
        uint64          _stepCount{ 0 };
        vector<uint16>  _listClock;
        vector<float32> _listClockAccumulator;
        vector<uint8>   _bytes3D;
        vector<uint8>   _componentSteps;
        vector<uint8>   _componentInputs;

        SW_DECLARE_STATE_IO()
        {
            io.value( _accumulator );
            io.value( _stepCount );
            io.list( _listClock );
            io.list( _listClockAccumulator );
            io.value( _bytes3D );
            io.value( _componentSteps );
            io.value( _componentInputs );
            io.end();
        }
    };

    /** @brief 사용자 값 하나의 바디에만 시간이 흐르게 고릅니다. */
    class SingleBodyStepFilter final : public IPhysicsStepFilter
    {
    public:
        explicit SingleBodyStepFilter( uint64 userData )
            : _userData{ userData }
        {
        }

        bool isStepped( uint64 userData ) const override { return userData == _userData; }

    private:
        uint64 _userData;
    };

    struct PhysicsClockStepTestInternal
    {
        static constexpr float32 kFrame         = 1.0f / 64.0f; ///< 고정 스텝(1/60)과 어긋나 프레임마다 걸음 수가 갈린다
        static constexpr float32 kStep          = 1.0f / 60.0f;
        static constexpr float32 kClockScale    = 4.0f;
        static constexpr uint64  kFastUserData  = 100;
        static constexpr uint64  kFloorUserData = 1;

        static void addFloor( GameObjectManager& manager )
        {
            SW_REQUIRE_NOT_NULL( test::PhysicsTestBodies::addBox( manager, "Floor", float3{ 0.0f, -0.5f, 0.0f }, float3{ 40.0f, 0.5f, 40.0f }, PhysicsBodyType::Static ) );
        }

        static RigidBodyComponent* addCrate( GameObjectManager& manager, const utf8* pName, const float3& position )
        {
            return test::PhysicsTestBodies::addBox( manager, pName, position, float3{ 0.5f, 0.5f, 0.5f }, PhysicsBodyType::Dynamic );
        }

        /** @brief @p object 에 @p target 을 미는 컴포넌트를 답니다. */
        static void addDriver( GameObject& object, RigidBodyComponent& target, const float3& force )
        {
            ClockStepDriverTestComponent* const pDriver = object.addComponent<ClockStepDriverTestComponent>();
            SW_REQUIRE_NOT_NULL( pDriver );
            pDriver->_pTarget = &target;
            pDriver->_force   = force;
        }

        /** @brief x = 1.5 에 선 얇은 정적 트리거를 둡니다. */
        static ClockStepTriggerRecorderTestComponent* addThinTrigger( GameObjectManager& manager )
        {
            GameObject* const         pObject = manager.createGameObject( hashed_string( "Trigger" ) );
            RigidBodyComponent* const pBody   = pObject->addComponent<RigidBodyComponent>();
            SW_EXPECT_TRUE( pBody != nullptr );
            PhysicsShapeDesc3D box;
            box._type        = PhysicsShapeType3D::Box;
            box._halfExtents = float3{ 0.025f, 1.0f, 1.0f };
            pBody->setShape( box );
            pBody->setBodyType( PhysicsBodyType::Static );
            pBody->setTrigger( true );
            pBody->setLayer( hashed_string( "Trigger" ) );
            pBody->setLocalPosition( float3{ 1.5f, 1.0f, 0.0f } );
            return pObject->addComponent<ClockStepTriggerRecorderTestComponent>();
        }

        /** @brief @p position 에 캐릭터를 세우고 @p recorder 가 그 자리를 적게 합니다. */
        static CharacterControllerComponent* addWalker( GameObjectManager& manager, const float3& position, ClockStepTriggerRecorderTestComponent& recorder )
        {
            GameObject* const                   pObject = manager.createGameObject( hashed_string( "Walker" ) );
            CharacterControllerComponent* const pWalker = pObject->addComponent<CharacterControllerComponent>();
            SW_EXPECT_TRUE( pWalker != nullptr );
            pWalker->setLocalPosition( position );
            recorder._pWalker = pWalker;
            return pWalker;
        }

        static uint16 addFastClock( GameObjectManager& manager )
        {
            const uint16 fast = manager.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
            SW_EXPECT_TRUE( manager.getTimeClocks().setScale( fast, kClockScale ) );
            return fast;
        }

        static void update( GameObjectManager& manager, uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                manager.update( GameSeconds{ kFrame } );
            }
        }

        static void expectSame( const float3& expected, const float3& actual )
        {
            SW_EXPECT_EQUAL( expected._x, actual._x );
            SW_EXPECT_EQUAL( expected._y, actual._y );
            SW_EXPECT_EQUAL( expected._z, actual._z );
        }

        static void expectSameBody( const IPhysicsScene3D& expectedScene, PhysicsBodyHandle expected, const IPhysicsScene3D& scene, PhysicsBodyHandle body )
        {
            float3     expectedPosition{};
            float3     position{};
            quaternion expectedRotation{};
            quaternion rotation{};
            SW_REQUIRE_TRUE( expectedScene.tryGetBodyTransform( expected, expectedPosition, expectedRotation ) );
            SW_REQUIRE_TRUE( scene.tryGetBodyTransform( body, position, rotation ) );
            expectSame( expectedPosition, position );
            SW_EXPECT_EQUAL( expectedRotation._z, rotation._z );
            SW_EXPECT_EQUAL( expectedRotation._w, rotation._w );
            expectSame( expectedScene.getLinearVelocity( expected ), scene.getLinearVelocity( body ) );
            expectSame( expectedScene.getAngularVelocity( expected ), scene.getAngularVelocity( body ) );
        }

        static PhysicsBodyHandle createBox( IPhysicsScene3D& scene, uint64 userData, const float3& position, const float3& halfExtents, PhysicsBodyType type )
        {
            PhysicsShapeDesc3D box;
            box._type        = PhysicsShapeType3D::Box;
            box._halfExtents = halfExtents;
            PhysicsBodyDesc3D desc;
            desc._listShape.push_back( box );
            desc._position               = position;
            desc._type                   = type;
            desc._userData               = userData;
            const PhysicsBodyHandle body = scene.createBody( desc );
            SW_EXPECT_TRUE( body.isValid() );
            return body;
        }

        static PhysicsBodyHandle createBox2D( IPhysicsScene2D& scene, uint64 userData, const float2& position, const float2& halfExtents, PhysicsBodyType type )
        {
            PhysicsShapeDesc2D box;
            box._type        = PhysicsShapeType2D::Box;
            box._halfExtents = halfExtents;
            PhysicsBodyDesc2D desc;
            desc._listShape.push_back( box );
            desc._position               = position;
            desc._type                   = type;
            desc._userData               = userData;
            const PhysicsBodyHandle body = scene.createBody( desc );
            SW_EXPECT_TRUE( body.isValid() );
            return body;
        }

        /** @brief 바닥 · 쌓은 상자 · 관절에 매달린 상자 · 키네마틱과 그것이 미는 상자입니다. */
        struct WorldBodies
        {
            static constexpr uint32 kCount = 5;

            PhysicsBodyHandle _arrDynamic[kCount]{};
            PhysicsBodyHandle _kinematic{};

            void create( IPhysicsScene3D& scene )
            {
                const float3 half{ 0.5f, 0.5f, 0.5f };
                (void)createBox( scene, kFloorUserData, float3{ 0.0f, -0.5f, 0.0f }, float3{ 40.0f, 0.5f, 40.0f }, PhysicsBodyType::Static );
                _arrDynamic[0] = createBox( scene, 2, float3{ 0.0f, 0.5f, 0.0f }, half, PhysicsBodyType::Dynamic );
                _arrDynamic[1] = createBox( scene, 3, float3{ 0.2f, 1.55f, 0.0f }, half, PhysicsBodyType::Dynamic );
                _arrDynamic[2] = createBox( scene, 4, float3{ 0.4f, 2.6f, 0.0f }, half, PhysicsBodyType::Dynamic );
                _arrDynamic[3] = createBox( scene, 5, float3{ 5.0f, 4.0f, 0.0f }, half, PhysicsBodyType::Dynamic );
                PhysicsJointDesc3D hinge;
                hinge._type   = PhysicsJointType::Hinge;
                hinge._bodyA  = _arrDynamic[3];
                hinge._anchor = float3{ 4.0f, 4.0f, 0.0f };
                hinge._axis   = float3{ 0.0f, 0.0f, 1.0f };
                SW_EXPECT_TRUE( scene.createJoint( hinge ).isValid() );
                _kinematic     = createBox( scene, 6, float3{ -8.0f, 0.5f, 0.0f }, half, PhysicsBodyType::Kinematic );
                _arrDynamic[4] = createBox( scene, 7, float3{ -6.9f, 0.5f, 0.0f }, half, PhysicsBodyType::Dynamic );
            }

            void moveKinematic( IPhysicsScene3D& scene, uint32 step ) const
            {
                const float32 x = -8.0f + static_cast<float32>( step + 1 ) * kStep;
                scene.moveKinematic( _kinematic, float3{ x, 0.5f, 0.0f }, quaternion{}, kStep );
            }
        };
    };
} // namespace

/**
 * @brief [PhysicsClockStepTest] 4 배속 시계의 강체(틱마다 힘) · 캐릭터는 30 프레임에 1 배속 120 프레임과 같은 자리 · 속도다
 * @details 변이: 빠른 오브젝트가 세계의 고정 스텝만 받으면 스텝 수가 1/4 이고, 추가 걸음의 힘을 거절하면 상자가 덜 간다.
 */
SW_TEST_CASE( PhysicsClockStepTest, FastClockBodiesEqualOneTimesFrames )
{
    using Internal                   = PhysicsClockStepTestInternal;
    constexpr uint32 kFastFrameCount = 30;

    GameObjectManager             oneTimes;
    GameObjectManager             fastClock;
    RigidBodyComponent*           arrCrate[2]{};
    CharacterControllerComponent* arrWalker[2]{};
    GameObjectManager* const      arrManager[2] = { &oneTimes, &fastClock };
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObjectManager& manager = *arrManager[index];
        Internal::addFloor( manager );
        arrCrate[index] = Internal::addCrate( manager, "Crate", float3{ 0.0f, 1.0f, 0.0f } );
        SW_REQUIRE_NOT_NULL( arrCrate[index] );
        Internal::addDriver( arrCrate[index]->getOwner(), *arrCrate[index], float3{ 8000.0f, 0.0f, 0.0f } );
        GameObject* const pWalkerObject = manager.createGameObject( hashed_string( "Walker" ) );
        arrWalker[index]                = pWalkerObject->addComponent<CharacterControllerComponent>();
        SW_REQUIRE_NOT_NULL( arrWalker[index] );
        arrWalker[index]->setLocalPosition( float3{ 0.0f, 0.05f, 8.0f } );
        if ( index == 1 )
        {
            const uint16 fast = Internal::addFastClock( manager );
            arrCrate[index]->getOwner().setTimeClock( fast );
            pWalkerObject->setTimeClock( fast );
        }
        manager.beginPlay();
        arrWalker[index]->setMoveVelocity( float3{ 2.0f, 0.0f, 0.0f } );
    }

    Internal::update( oneTimes, kFastFrameCount * 4 );
    Internal::update( fastClock, kFastFrameCount );

    SW_EXPECT_TRUE( arrCrate[0]->getLocalPosition()._x > 0.5f ); // 힘이 들었다
    SW_EXPECT_TRUE( arrWalker[0]->getSimulatedPosition()._x > 1.0f );
    Internal::expectSame( arrCrate[0]->getLocalPosition(), arrCrate[1]->getLocalPosition() );
    Internal::expectSame( arrCrate[0]->getLinearVelocity(), arrCrate[1]->getLinearVelocity() );
    Internal::expectSame( arrWalker[0]->getSimulatedPosition(), arrWalker[1]->getSimulatedPosition() );
    // 세계의 고정 스텝 수는 시계 배속과 무관하다.
    SW_EXPECT_TRUE( fastClock.getSubsystem<ScenePhysicsSubsystem>().getStepClock().getStepCount() < oneTimes.getSubsystem<ScenePhysicsSubsystem>().getStepClock().getStepCount() );
}

/**
 * @brief [PhysicsClockStepTest] 4 배속 캐릭터는 서 있는 세계 시계의 얇은 트리거를 1 배속과 같은 걸음에 밟고 벗어난다
 * @details 변이: 추가 걸음에서 동적이 아닌 쌍(캐릭터 속 바디 · 정적 트리거)을 빼면 진입 · 이탈이 다음 세계 걸음으로 밀려 적힌 자리가 갈린다.
 */
SW_TEST_CASE( PhysicsClockStepTest, FastClockWalkerCrossesStandingTriggerOnTheSameStep )
{
    using Internal                   = PhysicsClockStepTestInternal;
    constexpr uint32 kFastFrameCount = 30;

    GameObjectManager                      oneTimes;
    GameObjectManager                      fastClock;
    ClockStepTriggerRecorderTestComponent* arrRecorder[2]{};
    GameObjectManager* const               arrManager[2] = { &oneTimes, &fastClock };
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObjectManager& manager = *arrManager[index];
        Internal::addFloor( manager );
        arrRecorder[index] = Internal::addThinTrigger( manager );
        SW_REQUIRE_NOT_NULL( arrRecorder[index] );
        CharacterControllerComponent* const pWalker = Internal::addWalker( manager, float3{ 0.0f, 0.05f, 0.0f }, *arrRecorder[index] );
        SW_REQUIRE_NOT_NULL( pWalker );
        if ( index == 1 )
            pWalker->getOwner().setTimeClock( Internal::addFastClock( manager ) );
        manager.beginPlay();
        pWalker->setMoveVelocity( float3{ 3.0f, 0.0f, 0.0f } );
    }

    Internal::update( oneTimes, kFastFrameCount * 4 );
    Internal::update( fastClock, kFastFrameCount );

    for ( ClockStepTriggerRecorderTestComponent* const pRecorder : arrRecorder )
    {
        SW_REQUIRE_EQUAL( size_t{ 1 }, pRecorder->_listBeginX.size() );
        SW_REQUIRE_EQUAL( size_t{ 1 }, pRecorder->_listEndX.size() );
    }
    SW_EXPECT_EQUAL( arrRecorder[0]->_listBeginX[0], arrRecorder[1]->_listBeginX[0] );
    SW_EXPECT_EQUAL( arrRecorder[0]->_listEndX[0], arrRecorder[1]->_listEndX[0] );
}

/**
 * @brief [PhysicsClockStepTest] 빠른 시계의 정적 트리거 안에 선 세계 시계의 캐릭터는 진입 한 번뿐이고 이탈이 없다
 * @details 변이: 흐르는 정적 바디와 서 있는 캐릭터의 쌍을 갱신 대상으로 치면, 백엔드가 그 쌍을 보지 않는 추가 걸음마다 접촉이 빠졌다가 다시 난다.
 */
SW_TEST_CASE( PhysicsClockStepTest, FastClockTriggerKeepsStandingWalkerInside )
{
    using Internal = PhysicsClockStepTestInternal;
    GameObjectManager manager;
    Internal::addFloor( manager );
    ClockStepTriggerRecorderTestComponent* const pRecorder = Internal::addThinTrigger( manager );
    SW_REQUIRE_NOT_NULL( pRecorder );
    SW_REQUIRE_NOT_NULL( Internal::addWalker( manager, float3{ 1.5f, 0.05f, 0.0f }, *pRecorder ) );
    pRecorder->getOwner().setTimeClock( Internal::addFastClock( manager ) );
    manager.beginPlay();

    Internal::update( manager, 30 );

    SW_EXPECT_EQUAL( size_t{ 1 }, pRecorder->_listBeginX.size() );
    SW_EXPECT_EQUAL( size_t{ 0 }, pRecorder->_listEndX.size() );
}

/**
 * @brief [PhysicsClockStepTest] 빠른 시계의 바디가 있어도 떨어진 세계 시계의 상자 더미는 비트까지 같다
 * @details 변이: 추가 걸음에 세계 바디를 세우지 않거나 접촉 캐시를 되돌리지 않으면 더미의 자리가 갈린다.
 */
SW_TEST_CASE( PhysicsClockStepTest, FastClockBodyLeavesWorldBodiesUnchanged )
{
    using Internal = PhysicsClockStepTestInternal;

    GameObjectManager        plain;
    GameObjectManager        withFast;
    RigidBodyComponent*      arrStack[2][3]{};
    GameObjectManager* const arrManager[2] = { &plain, &withFast };
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObjectManager& manager = *arrManager[index];
        Internal::addFloor( manager );
        arrStack[index][0] = Internal::addCrate( manager, "Bottom", float3{ 0.0f, 0.5f, 0.0f } );
        arrStack[index][1] = Internal::addCrate( manager, "Middle", float3{ 0.2f, 1.55f, 0.0f } );
        arrStack[index][2] = Internal::addCrate( manager, "Top", float3{ 0.4f, 2.6f, 0.0f } );
        if ( index == 1 )
        {
            RigidBodyComponent* const pFast = Internal::addCrate( manager, "Fast", float3{ 12.0f, 3.0f, 0.0f } );
            SW_REQUIRE_NOT_NULL( pFast );
            pFast->getOwner().setTimeClock( Internal::addFastClock( manager ) );
        }
        manager.beginPlay();
    }

    Internal::update( plain, 60 );
    Internal::update( withFast, 60 );

    for ( uint32 box = 0; box < 3; ++box )
    {
        SW_REQUIRE_NOT_NULL( arrStack[1][box] );
        Internal::expectSame( arrStack[0][box]->getLocalPosition(), arrStack[1][box]->getLocalPosition() );
        Internal::expectSame( arrStack[0][box]->getLinearVelocity(), arrStack[1][box]->getLinearVelocity() );
    }
}

/**
 * @brief [PhysicsClockStepTest] 빠른 시계의 틱이 세계 바디에 거는 힘은 세계 걸음에만 든다 — 1 배속 틱이 미는 것과 같다
 * @details 변이: 추가 걸음의 입력을 받으면 다음 세계 스텝에 겹쳐 쌓여 상자가 더 멀리 간다.
 */
SW_TEST_CASE( PhysicsClockStepTest, FastClockInputOnWorldBodyAppliesOncePerWorldStep )
{
    using Internal = PhysicsClockStepTestInternal;

    GameObjectManager        oneTimes;
    GameObjectManager        fastDriver;
    RigidBodyComponent*      arrCrate[2]{};
    GameObjectManager* const arrManager[2] = { &oneTimes, &fastDriver };
    for ( uint32 index = 0; index < 2; ++index )
    {
        GameObjectManager& manager = *arrManager[index];
        Internal::addFloor( manager );
        arrCrate[index] = Internal::addCrate( manager, "Crate", float3{ 0.0f, 0.5f, 0.0f } );
        SW_REQUIRE_NOT_NULL( arrCrate[index] );
        GameObject* const pDriverObject = manager.createGameObject( hashed_string( "Driver" ) );
        Internal::addDriver( *pDriverObject, *arrCrate[index], float3{ 8000.0f, 0.0f, 0.0f } );
        if ( index == 1 )
            pDriverObject->setTimeClock( Internal::addFastClock( manager ) );
        manager.beginPlay();
    }

    Internal::update( oneTimes, 60 );
    Internal::update( fastDriver, 60 );

    SW_EXPECT_TRUE( arrCrate[0]->getLocalPosition()._x > 0.5f );
    Internal::expectSame( arrCrate[0]->getLocalPosition(), arrCrate[1]->getLocalPosition() );
    Internal::expectSame( arrCrate[0]->getLinearVelocity(), arrCrate[1]->getLinearVelocity() );
}

/**
 * @brief [PhysicsClockStepTest] 3D: 일부만 흐른 걸음을 끼워도 서 있는 바디(더미 · 관절 · 키네마틱이 미는 상자)는 비트까지 같고, 흐른 바디는 걸음 수만큼 간다
 */
SW_TEST_CASE( PhysicsClockStepTest, PartialSteps3DKeepStandingBodiesAndAdvanceSteppedOnes )
{
    using Internal                      = PhysicsClockStepTestInternal;
    constexpr uint32 kIterationCount    = 90;
    constexpr uint32 kPartialPerIterate = 3;

    const PhysicsSubsystem&           system         = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene3D> pPlain         = system.createScene3D();
    const unique_ptr<IPhysicsScene3D> pMixed         = system.createScene3D();
    const unique_ptr<IPhysicsScene3D> pFastReference = system.createScene3D();
    SW_REQUIRE_NOT_NULL( pPlain );
    SW_REQUIRE_NOT_NULL( pMixed );
    SW_REQUIRE_NOT_NULL( pFastReference );

    Internal::WorldBodies plain;
    Internal::WorldBodies mixed;
    plain.create( *pPlain );
    mixed.create( *pMixed );
    const float3            fastPosition{ 12.0f, 3.0f, 0.0f };
    const float3            half{ 0.5f, 0.5f, 0.5f };
    const PhysicsBodyHandle fast = Internal::createBox( *pMixed, Internal::kFastUserData, fastPosition, half, PhysicsBodyType::Dynamic );
    (void)Internal::createBox( *pFastReference, Internal::kFloorUserData, float3{ 0.0f, -0.5f, 0.0f }, float3{ 40.0f, 0.5f, 40.0f }, PhysicsBodyType::Static );
    const PhysicsBodyHandle reference = Internal::createBox( *pFastReference, Internal::kFastUserData, fastPosition, half, PhysicsBodyType::Dynamic );

    const SingleBodyStepFilter filter{ Internal::kFastUserData };
    for ( uint32 iteration = 0; iteration < kIterationCount; ++iteration )
    {
        plain.moveKinematic( *pPlain, iteration );
        pPlain->step( Internal::kStep );
        mixed.moveKinematic( *pMixed, iteration );
        pMixed->step( Internal::kStep );
        pFastReference->step( Internal::kStep );
        for ( uint32 partial = 0; partial < kPartialPerIterate; ++partial )
        {
            pMixed->beginPartialStep( filter );
            pMixed->step( Internal::kStep );
            pMixed->endPartialStep();
            pFastReference->step( Internal::kStep );
        }
    }

    for ( uint32 index = 0; index < Internal::WorldBodies::kCount; ++index )
    {
        Internal::expectSameBody( *pPlain, plain._arrDynamic[index], *pMixed, mixed._arrDynamic[index] );
    }
    Internal::expectSameBody( *pFastReference, reference, *pMixed, fast );
}

/**
 * @brief [PhysicsClockStepTest] 2D: 일부만 흐른 걸음을 끼워도 서 있는 바디와 흐른 바디가 각자의 1 배속과 같다
 * @details Box2D 는 잠재움 · 질량 0 으로 세워 비트까지 같지는 않다(`Box2DPhysicsScene::beginPartialStep`).
 */
SW_TEST_CASE( PhysicsClockStepTest, PartialSteps2DKeepStandingBodiesAndAdvanceSteppedOnes )
{
    using Internal                       = PhysicsClockStepTestInternal;
    constexpr uint32  kIterationCount    = 60;
    constexpr uint32  kPartialPerIterate = 3;
    constexpr float32 kTolerance         = 0.02f;

    const PhysicsSubsystem&           system         = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene2D> pPlain         = system.createScene2D();
    const unique_ptr<IPhysicsScene2D> pMixed         = system.createScene2D();
    const unique_ptr<IPhysicsScene2D> pFastReference = system.createScene2D();
    SW_REQUIRE_NOT_NULL( pPlain );
    SW_REQUIRE_NOT_NULL( pMixed );
    SW_REQUIRE_NOT_NULL( pFastReference );

    const float2      floorPosition{ 0.0f, -0.5f };
    const float2      floorHalf{ 40.0f, 0.5f };
    const float2      half{ 0.5f, 0.5f };
    const float2      standingPosition{ 0.0f, 3.0f };
    const float2      fastPosition{ 12.0f, 3.0f };
    PhysicsBodyHandle arrStanding[2]{};
    for ( uint32 index = 0; index < 2; ++index )
    {
        IPhysicsScene2D& scene = index == 0 ? *pPlain : *pMixed;
        (void)Internal::createBox2D( scene, Internal::kFloorUserData, floorPosition, floorHalf, PhysicsBodyType::Static );
        arrStanding[index] = Internal::createBox2D( scene, 2, standingPosition, half, PhysicsBodyType::Dynamic );
        scene.setLinearVelocity( arrStanding[index], float2{ 1.0f, 0.0f } );
    }
    const PhysicsBodyHandle fast = Internal::createBox2D( *pMixed, Internal::kFastUserData, fastPosition, half, PhysicsBodyType::Dynamic );
    (void)Internal::createBox2D( *pFastReference, Internal::kFloorUserData, floorPosition, floorHalf, PhysicsBodyType::Static );
    const PhysicsBodyHandle reference = Internal::createBox2D( *pFastReference, Internal::kFastUserData, fastPosition, half, PhysicsBodyType::Dynamic );

    const SingleBodyStepFilter filter{ Internal::kFastUserData };
    for ( uint32 iteration = 0; iteration < kIterationCount; ++iteration )
    {
        pPlain->step( Internal::kStep );
        pMixed->step( Internal::kStep );
        pFastReference->step( Internal::kStep );
        for ( uint32 partial = 0; partial < kPartialPerIterate; ++partial )
        {
            pMixed->beginPartialStep( filter );
            pMixed->step( Internal::kStep );
            pMixed->endPartialStep();
            pFastReference->step( Internal::kStep );
        }
    }

    float2  expectedPosition{};
    float2  position{};
    float32 expectedAngle = 0.0f;
    float32 angle         = 0.0f;
    SW_REQUIRE_TRUE( pPlain->tryGetBodyTransform( arrStanding[0], expectedPosition, expectedAngle ) );
    SW_REQUIRE_TRUE( pMixed->tryGetBodyTransform( arrStanding[1], position, angle ) );
    SW_EXPECT_NEAR( expectedPosition._x, position._x, kTolerance );
    SW_EXPECT_NEAR( expectedPosition._y, position._y, kTolerance );
    SW_REQUIRE_TRUE( pFastReference->tryGetBodyTransform( reference, expectedPosition, expectedAngle ) );
    SW_REQUIRE_TRUE( pMixed->tryGetBodyTransform( fast, position, angle ) );
    SW_EXPECT_NEAR( expectedPosition._x, position._x, kTolerance );
    SW_EXPECT_NEAR( expectedPosition._y, position._y, kTolerance );
}

/** @brief [PhysicsClockStepTest] 시계 누적기 하나나 컴포넌트 목록이 틀린 리플레이 키는 거절하고 세계 누적기 · 스텝 수도 바꾸지 않는다 */
SW_TEST_CASE( PhysicsClockStepTest, RejectedRestoreLeavesTheClockUnchanged )
{
    GameObjectManager      manager;
    ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    vector<uint8>          original;
    SW_REQUIRE_TRUE( physics.writeSimulationState( original ) );

    PhysicsSimulationStateLayout layout;
    Archive                      archive( original.data(), original.size() );
    SW_REQUIRE_TRUE( layout.readState( archive ) );
    layout._accumulator          = 0.004f;
    layout._stepCount            = 7;
    layout._listClock            = { 1 };
    layout._listClockAccumulator = { -1.0f }; // 음수는 누적기가 받지 않는다
    vector<uint8> broken;
    SW_REQUIRE_TRUE( StateIO::writeBytes( layout, broken ) );

    const unordered_map<uint64, uint64>     mapObjectID;
    const SubsystemSimulationRestoreContext context{ mapObjectID };
    SW_EXPECT_LOG( "ScenePhysicsSubsystem.SimulationStateUnread" );
    SW_EXPECT_FALSE( physics.restoreSimulationState( span<const uint8>{ broken.data(), broken.size() }, context ) );
    vector<uint8> after;
    SW_REQUIRE_TRUE( physics.writeSimulationState( after ) );
    SW_EXPECT_TRUE( after == original );

    // 같은 배치에 값만 맞추면 받는다 — 위의 거절이 배치가 어긋나서가 아니다.
    layout._listClockAccumulator = { 0.002f };
    vector<uint8> valid;
    SW_REQUIRE_TRUE( StateIO::writeBytes( layout, valid ) );
    SW_EXPECT_TRUE( physics.restoreSimulationState( span<const uint8>{ valid.data(), valid.size() }, context ) );
    SW_REQUIRE_TRUE( physics.writeSimulationState( after ) );
    SW_EXPECT_TRUE( after == valid );

    // 시계는 맞고 컴포넌트 목록만 깨진 키도 시계를 바꾸지 않는다.
    layout._stepCount       = 9;
    layout._componentInputs = { 0xFF };
    SW_REQUIRE_TRUE( StateIO::writeBytes( layout, broken ) );
    SW_EXPECT_LOG( "ScenePhysicsSubsystem.SimulationStateUnread" );
    SW_EXPECT_FALSE( physics.restoreSimulationState( span<const uint8>{ broken.data(), broken.size() }, context ) );
    SW_REQUIRE_TRUE( physics.writeSimulationState( after ) );
    SW_EXPECT_TRUE( after == valid );
}

SW_TEST_FILE_END()

#include "TestPhysicsClockStep.cpp.gen.inl"
