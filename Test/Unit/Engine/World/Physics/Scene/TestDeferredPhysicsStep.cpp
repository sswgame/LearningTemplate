// DeferredPhysicsStepTest — 프레임의 마지막 고정 스텝을 워커로 미뤄도(`setAsyncStepEnabled`) 틱이 읽는 시뮬레이션 상태와 이벤트는 미루지 않은 것과 비트까지 같고, 그림만 한 스텝 늦다.
// 결정적 실행 · 동기 요구 구독 · 2D 씬에서는 미루지 않고, 미룬 스텝이 도는 중에 원점을 옮기거나 씬을 비워도 합류한다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"

namespace sw
{
    /**
     * @brief 틱마다 물리 상태를 읽어 적고, 읽은 값으로 다음 입력을 정하는 컴포넌트입니다.
     * @details 강체는 읽은 속도를 줄여 다시 받고 캐릭터는 딛고 있으면 뛴다. 틱이 끝나지 않은 스텝의 상태를 읽으면 입력이 달라져 뒤의 모든 스텝이 갈린다.
     */
    REFLECT( HideInMenu )
    class DeferredStepDriverTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        RigidBodyComponent*           _pBody{ nullptr };
        CharacterControllerComponent* _pWalker{ nullptr };
        vector<float3>                _listState{}; ///< 틱이 읽은 값(자기 것만 쓴다)

        explicit DeferredStepDriverTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& /*context*/ ) override
        {
            if ( _pBody != nullptr )
            {
                const float3 velocity = _pBody->getLinearVelocity();
                _listState.push_back( velocity );
                _pBody->setLinearVelocity( velocity * 0.9f );
            }
            if ( _pWalker != nullptr )
            {
                _listState.push_back( _pWalker->getSimulatedPosition() );
                _listState.push_back( _pWalker->getVelocity() );
                if ( _pWalker->isGrounded() )
                    _pWalker->jump( 3.0f );
            }
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestDeferredPhysicsStep )

using namespace sw;

namespace
{
    struct DeferredPhysicsStepTestInternal
    {
        static RigidBodyComponent* addCrate( GameObjectManager& manager, const utf8* pName, const float3& position )
        {
            return test::PhysicsTestBodies::addBox( manager, pName, position, float3{ 0.5f, 0.5f, 0.5f }, PhysicsBodyType::Dynamic );
        }

        static CharacterControllerComponent* addWalker( GameObjectManager& manager, const float3& position )
        {
            CharacterControllerComponent* const pWalker = manager.createGameObject( hashed_string( "Walker" ) )->addComponent<CharacterControllerComponent>();
            if ( pWalker != nullptr )
                pWalker->setLocalPosition( position );
            return pWalker;
        }

        static void expectSame( const float3& expected, const float3& actual )
        {
            SW_EXPECT_EQUAL( expected._x, actual._x );
            SW_EXPECT_EQUAL( expected._y, actual._y );
            SW_EXPECT_EQUAL( expected._z, actual._z );
        }
    };

    /** @brief 쌓이는 상자 둘과 트리거를 지나며 뛰는 캐릭터를 스텝 수가 0 · 1 · 2 이상으로 갈리는 프레임들로 돌린 기록입니다. */
    struct DeferredPhysicsStepRun
    {
        vector<float3>                         _listState{}; ///< 틱마다 읽은 상태와 마지막 상태
        vector<PhysicsContactEvents::LogEntry> _listLog{};   ///< 나눠 준 시작 · 끝
        uint32                                 _launchedFrameCount{ 0 };
        uint64                                 _stepCount{ 0 };

        explicit DeferredPhysicsStepRun( bool bDefer )
        {
            using Internal                      = DeferredPhysicsStepTestInternal;
            constexpr float32 kArrFrameTime[]   = { 0.013f, 0.007f, 1.0f / 60.0f, 0.045f };
            constexpr uint32  kFrameCount       = 100;
            const test::ScopedDeterministicRunPolicy policy{ false };
            GameObjectManager                        manager;
            ScenePhysicsSubsystem&                   physics = manager.getSubsystem<ScenePhysicsSubsystem>();
            physics.setAsyncStepEnabled( bDefer );

            SW_REQUIRE_NOT_NULL( test::PhysicsTestBodies::addBox( manager, "Floor", float3{ 0.0f, -0.5f, 0.0f }, float3{ 40.0f, 0.5f, 40.0f }, PhysicsBodyType::Static ) );
            RigidBodyComponent* const pTrigger = test::PhysicsTestBodies::addBox( manager, "Trigger", float3{ 1.5f, 1.0f, 8.0f }, float3{ 0.25f, 4.0f, 1.0f }, PhysicsBodyType::Static );
            SW_REQUIRE_NOT_NULL( pTrigger );
            pTrigger->setTrigger( true );
            pTrigger->setLayer( hashed_string( "Trigger" ) );
            RigidBodyComponent* const           pLower  = Internal::addCrate( manager, "Lower", float3{ 0.0f, 1.0f, 0.0f } );
            RigidBodyComponent* const           pUpper  = Internal::addCrate( manager, "Upper", float3{ 0.3f, 2.5f, 0.0f } );
            CharacterControllerComponent* const pWalker = Internal::addWalker( manager, float3{ 0.0f, 0.5f, 8.0f } );
            SW_REQUIRE_NOT_NULL( pLower );
            SW_REQUIRE_NOT_NULL( pUpper );
            SW_REQUIRE_NOT_NULL( pWalker );
            DeferredStepDriverTestComponent* const pBodyDriver   = pUpper->getOwner().addComponent<DeferredStepDriverTestComponent>();
            DeferredStepDriverTestComponent* const pWalkerDriver = pWalker->getOwner().addComponent<DeferredStepDriverTestComponent>();
            SW_REQUIRE_NOT_NULL( pBodyDriver );
            SW_REQUIRE_NOT_NULL( pWalkerDriver );
            pBodyDriver->_pBody     = pUpper;
            pWalkerDriver->_pWalker = pWalker;
            manager.beginPlay();
            pWalker->setMoveVelocity( float3{ 2.0f, 0.0f, 0.0f } );

            for ( uint32 frame = 0; frame < kFrameCount; ++frame )
            {
                manager.update( GameSeconds{ kArrFrameTime[frame % 4] } );
                if ( physics.getDeferredStep() == PhysicsDeferredStep::Launched )
                    ++_launchedFrameCount;
            }
            physics.completeDeferredStep(); // 마지막 프레임이 미룬 스텝

            _listState = pBodyDriver->_listState;
            _listState.insert( _listState.end(), pWalkerDriver->_listState.begin(), pWalkerDriver->_listState.end() );
            for ( const RigidBodyComponent* const pBody : { pLower, pUpper } )
            {
                float3     position{};
                quaternion rotation{};
                SW_REQUIRE_TRUE( physics.findScene3D()->tryGetBodyTransform( pBody->getBodyHandle(), position, rotation ) );
                _listState.push_back( position );
                _listState.push_back( pBody->getLinearVelocity() );
                _listState.push_back( pBody->getAngularVelocity() );
            }
            _listState.push_back( pWalker->getSimulatedPosition() );
            physics.getContacts().collectLog( _listLog );
            _stepCount = physics.getStepClock().getStepCount();
        }
    };

    /** @brief 떨어지는 강체 · 캐릭터의 그린 높이를 반 스텝짜리 프레임마다 적은 것입니다. */
    struct DeferredPhysicsDrawnRun
    {
        vector<float32> _listBodyY{};
        vector<float32> _listWalkerY{};

        explicit DeferredPhysicsDrawnRun( bool bDefer )
        {
            using Internal = DeferredPhysicsStepTestInternal;
            const test::ScopedDeterministicRunPolicy policy{ false };
            GameObjectManager                        manager;
            manager.getSubsystem<ScenePhysicsSubsystem>().setAsyncStepEnabled( bDefer );
            const RigidBodyComponent* const           pBody   = Internal::addCrate( manager, "Ball", float3{ 0.0f, 500.0f, 0.0f } );
            const CharacterControllerComponent* const pWalker = Internal::addWalker( manager, float3{ 50.0f, 500.0f, 0.0f } );
            SW_REQUIRE_NOT_NULL( pBody );
            SW_REQUIRE_NOT_NULL( pWalker );
            manager.beginPlay();
            for ( uint32 frame = 0; frame < 80; ++frame )
            {
                manager.update( GameSeconds{ test::PhysicsTestBodies::kFrame * 0.5f } );
                _listBodyY.push_back( pBody->getWorldPosition()._y );
                _listWalkerY.push_back( pWalker->getWorldPosition()._y );
            }
        }
    };
} // namespace

/**
 * @brief [DeferredPhysicsStepTest] 미룬 판의 틱이 읽는 속도 · 자리, 마지막 상태, 나눠 준 접촉 · 겹침이 미루지 않은 판과 비트까지 같다
 * @details 변이: 결과를 싣는 자리(`completeFrameJob`)가 틱 뒤로 가면 틱이 한 스텝 앞 속도를 읽어 정한 속도 · 뜀이 어긋난다. 이벤트를 다음 프레임의 `beginFrame` 이 지우면 기록 수가 준다.
 */
SW_TEST_CASE( DeferredPhysicsStepTest, DeferredStepMatchesSyncStep )
{
    const DeferredPhysicsStepRun syncRun( false );
    const DeferredPhysicsStepRun deferredRun( true );
    SW_EXPECT_EQUAL( 0u, syncRun._launchedFrameCount );
    SW_REQUIRE_TRUE( deferredRun._launchedFrameCount > 50 ); // 스텝이 있는 프레임은 모두 미뤘다
    SW_EXPECT_TRUE( syncRun._stepCount == deferredRun._stepCount );

    SW_REQUIRE_EQUAL( syncRun._listState.size(), deferredRun._listState.size() );
    for ( size_t index = 0; index < syncRun._listState.size(); ++index )
    {
        DeferredPhysicsStepTestInternal::expectSame( syncRun._listState[index], deferredRun._listState[index] );
    }

    // 몇 번째 스텝까지 돈 프레임이 나눠 줬는지(`_stepIndex`)는 미루면 다를 수 있다. 오브젝트 id 는 판마다 새로 난다.
    SW_REQUIRE_TRUE( syncRun._listLog.size() >= 4 ); // 바닥 · 상자끼리의 시작, 트리거의 진입 · 이탈
    SW_REQUIRE_EQUAL( syncRun._listLog.size(), deferredRun._listLog.size() );
    for ( size_t index = 0; index < syncRun._listLog.size(); ++index )
    {
        const PhysicsContactEvents::LogEntry& expected = syncRun._listLog[index];
        const PhysicsContactEvents::LogEntry& actual   = deferredRun._listLog[index];
        SW_EXPECT_TRUE( expected._phase == actual._phase );
        SW_EXPECT_EQUAL( expected._bOverlap, actual._bOverlap );
        SW_EXPECT_EQUAL( expected._impulse, actual._impulse );
        DeferredPhysicsStepTestInternal::expectSame( expected._point, actual._point );
    }
}

/**
 * @brief [DeferredPhysicsStepTest] 미룬 판의 그림은 스텝이 있는 프레임과 없는 프레임 모두 한 스텝(두 프레임) 앞의 그림이다
 * @details 변이: 스텝이 없는 프레임(`Loaded`)이 제때의 두 자세를 그리면 프레임마다 한 스텝 앞뒤로 흔들린다.
 */
SW_TEST_CASE( DeferredPhysicsStepTest, DrawnPoseIsExactlyOneStepBehind )
{
    constexpr float32             kTolerance = 1.0e-2f; // 500 m 높이의 부동소수 간격과 알파 반올림. 비교 끝의 한 스텝은 0.1 m 다
    const DeferredPhysicsDrawnRun syncRun( false );
    const DeferredPhysicsDrawnRun deferredRun( true );
    for ( size_t frame = 8; frame < syncRun._listBodyY.size(); ++frame )
    {
        SW_EXPECT_NEAR( syncRun._listBodyY[frame - 2], deferredRun._listBodyY[frame], kTolerance );
        SW_EXPECT_NEAR( syncRun._listWalkerY[frame - 2], deferredRun._listWalkerY[frame], kTolerance );
    }
    SW_EXPECT_TRUE( deferredRun._listBodyY.back() - syncRun._listBodyY.back() > 5.0f * kTolerance );
    SW_EXPECT_TRUE( deferredRun._listWalkerY.back() - syncRun._listWalkerY.back() > 5.0f * kTolerance );
}

/** @brief [DeferredPhysicsStepTest] 결정적 실행 · 동기 요구 구독이 사는 동안 · 2D 씬이 있으면 미루지 않는다 */
SW_TEST_CASE( DeferredPhysicsStepTest, DeterministicAndSyncScenesDoNotDefer )
{
    using Internal = DeferredPhysicsStepTestInternal;
    const test::ScopedDeterministicRunPolicy policy{ true };
    GameObjectManager                        manager;
    ScenePhysicsSubsystem&                   physics= manager.getSubsystem<ScenePhysicsSubsystem>();
    SW_REQUIRE_NOT_NULL( Internal::addCrate( manager, "Crate", float3{ 0.0f, 100.0f, 0.0f } ) );
    physics.setAsyncStepEnabled( true );
    manager.beginPlay();
    const float32 frame = test::PhysicsTestBodies::kFrame * 1.5f; // 프레임마다 스텝이 하나는 있다
    manager.update( GameSeconds{ frame } );
    manager.update( GameSeconds{ frame } );
    SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::None );

    {
        const test::ScopedDeterministicRunPolicy background{ false };
        SW_REQUIRE_TRUE( FrameJob::isBackgroundAvailable() );
        manager.update( GameSeconds{ frame } );
        SW_REQUIRE_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::Launched );
        const uint64 stepCount = physics.getStepClock().getStepCount();

        Subscription syncSubscription = physics.requireSyncStep(); // 넘긴 스텝을 이 자리에서 끝낸다
        SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::None );
        SW_EXPECT_TRUE( physics.getStepClock().getStepCount() == stepCount );
        manager.update( GameSeconds{ frame } );
        SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::None );

        syncSubscription.reset();
        manager.update( GameSeconds{ frame } );
        SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::Launched );

        SW_REQUIRE_NOT_NULL( physics.getScene2D() );
        manager.update( GameSeconds{ frame } );
        SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::None );
    }
}

/** @brief [DeferredPhysicsStepTest] 미룬 스텝이 워커에 있는 동안 원점을 옮기면 먼저 끝내고 옮긴다. 옮긴 것과 옮기지 않은 것의 끝 자리가 같다 */
SW_TEST_CASE( DeferredPhysicsStepTest, OriginShiftFinishesTheLaunchedStep )
{
    using Internal = DeferredPhysicsStepTestInternal;
    const test::ScopedDeterministicRunPolicy policy{ false };
    float3                                   arrBody[2]{};
    float3                                   arrWalker[2]{};
    for ( uint32 pass = 0; pass < 2; ++pass )
    {
        Scene                               scene{ "DeferredShift" };
        GameObjectManager&                  manager = *scene.getObjectManager();
        ScenePhysicsSubsystem&              physics = manager.getSubsystem<ScenePhysicsSubsystem>();
        RigidBodyComponent* const           pBody   = Internal::addCrate( manager, "Ball", float3{ 0.0f, 500.0f, 0.0f } );
        CharacterControllerComponent* const pWalker = Internal::addWalker( manager, float3{ 50.0f, 500.0f, 0.0f } );
        SW_REQUIRE_NOT_NULL( pBody );
        SW_REQUIRE_NOT_NULL( pWalker );
        physics.setAsyncStepEnabled( true );
        manager.beginPlay();
        test::PhysicsTestBodies::runFrames( manager, 2 );
        pBody->setLinearVelocity( float3{ 60.0f, 0.0f, 0.0f } );
        for ( uint32 frame = 0; frame < 30; ++frame )
        {
            manager.update( GameSeconds{ test::PhysicsTestBodies::kFrame * 1.5f } );
            const bool bShift = pass == 1 && ( frame == 10 || frame == 20 );
            if ( bShift == false )
                continue;
            SW_REQUIRE_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::Launched );
            SW_REQUIRE_TRUE( scene.shiftWorldOrigin( frame == 10 ? double3{ 128.0, 0.0, 64.0 } : double3{} ) );
            SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::Loaded );
        }
        arrBody[pass]   = pBody->getWorldPosition();
        arrWalker[pass] = pWalker->getWorldPosition();
        manager.endPlay();
    }
    SW_REQUIRE_TRUE( arrBody[0]._x > 20.0f );
    SW_EXPECT_NEAR( arrBody[0]._x, arrBody[1]._x, 2.0e-2f );
    SW_EXPECT_NEAR( arrBody[0]._y, arrBody[1]._y, 2.0e-2f );
    SW_EXPECT_NEAR( arrWalker[0]._y, arrWalker[1]._y, 2.0e-2f );
}

/** @brief [DeferredPhysicsStepTest] 미룬 스텝이 워커에 있는 동안 오브젝트를 지우거나 씬을 비워도 합류하고 그 스텝을 버린다 */
SW_TEST_CASE( DeferredPhysicsStepTest, ClearingTheSceneDropsTheLaunchedStep )
{
    using Internal = DeferredPhysicsStepTestInternal;
    const test::ScopedDeterministicRunPolicy policy{ false };
    GameObjectManager                        manager;
    ScenePhysicsSubsystem&                   physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    RigidBodyComponent* const                pFirst  = Internal::addCrate( manager, "First", float3{ 0.0f, 100.0f, 0.0f } );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( Internal::addCrate( manager, "Second", float3{ 5.0f, 100.0f, 0.0f } ) );
    physics.setAsyncStepEnabled( true );
    manager.beginPlay();
    const float32 frame = test::PhysicsTestBodies::kFrame * 1.5f;
    manager.update( GameSeconds{ frame } );
    SW_REQUIRE_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::Launched );

    manager.destroyGameObject( &pFirst->getOwner() );
    manager.update( GameSeconds{ frame } ); // 첫 단계가 스텝을 실은 뒤 파괴 단계가 바디를 놓는다
    SW_EXPECT_EQUAL( 1u, physics.getComponentCount() );
    SW_REQUIRE_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::Launched );

    manager.clear( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::None );
    SW_EXPECT_NULL( physics.findScene3D() );
    manager.update( GameSeconds{ frame } );
    SW_EXPECT_TRUE( physics.getDeferredStep() == PhysicsDeferredStep::None );
}

SW_TEST_FILE_END()

#include "TestDeferredPhysicsStep.cpp.gen.inl"
