#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/VectorMath.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/InterpToMovementComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"

#include <limits>

namespace sw
{
    /**
     * @brief 넷 키트처럼 자기 주 틱에서 씬에 서버 틱을 알리는 컴포넌트입니다. 알리는 차이가 프레임마다 1 씩 늘어 한 프레임 늦게 읽으면 값이 어긋난다.
     * @details 시작할 때 자기 주 틱을 서버 틱 알림 틱으로 건다(`ControlSystem::setServerTickSource`) — 바닥 서브틱이 그 뒤에 돈다.
     */
    REFLECT( HideInMenu )
    struct ServerTickSourceTestComponent : public Component
    {
        REFLECT_BODY();
        uint32 _lastServerTick = 0; ///< 이번 프레임에 알린 서버 틱
        int64  _offset         = 100;

        explicit ServerTickSourceTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onBeginPlay() override
        {
            Component::onBeginPlay();
            ControlSystem::getOrCreate( *getOwner().getMutableManager() ).setServerTickSource( ComponentTestAccess::getTickHandle( *this ) );
        }

        void onTick( TickContext& context ) override
        {
            Component::onTick( context );
            ControlSystem* pControl = ControlSystem::find( *getOwner().getManager() ); // 틱 본문은 읽기 매니저 — 서버 틱 발행은 ControlSystem 의 몫이다
            if ( pControl == nullptr )
                return;
            ++_offset;
            const int64 serverTick = static_cast<int64>( pControl->getTick() ) + _offset;
            pControl->publishServerTick( serverTick );
            _lastServerTick = static_cast<uint32>( serverTick );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestInterpToMovement )

// InterpToMovementTest — 틱 함수 바닥의 자리 계산(왕복 · 고리)과, 바닥이 서버 틱을 알리는 틱 뒤에 돌아 같은 프레임에 알린 틱의 자리에 서는지 본다(서브틱 선행 조건, 씬 순회 없음).

using namespace sw;

namespace
{
    /** @struct InterpToMovementComponentTestAccess @brief `InterpToMovementComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InterpToMovementComponentTestAccess
    {
        static constexpr const utf8* kComputeOffset = "computeOffset";
        static constexpr const utf8* kComputeTurn = "computeTurn";

        static float3  computeOffset( const vector<float3>& listWaypoint, Duration segmentSeconds, LoopMode loopMode, float64 seconds ) { return test::ReflectedMethod<float3( const vector<float3>&, Duration, LoopMode, float64 )>::callStatic<InterpToMovementComponent>( kComputeOffset, listWaypoint, segmentSeconds, loopMode, seconds ); }
        static float32 computeTurn( Radians turnRate, float64 seconds ) { return test::ReflectedMethod<float32( Radians, float64 )>::callStatic<InterpToMovementComponent>( kComputeTurn, turnRate, seconds ); }
    };

    /** @brief 서버 틱을 알리는 오브젝트와 바닥 둘을 둔 씬입니다. 바닥은 x 로 1 초에 1 m 씩 가는 직선(1000 초 구간)이라 x 가 곧 서버 틱의 시각이다. */
    struct TickedMoverOrderFixture
    {
        static constexpr uint32 kMoverCount = 2;

        GameObjectManager              _manager;
        ServerTickSourceTestComponent* _pSource{ nullptr };
        SceneComponent*                _arrMoverRoot[kMoverCount]{};

        TickedMoverOrderFixture()
        {
            (void)ControlSystem::getOrCreate( _manager );
            const vector<float3> listWaypoint{
                float3{ 1000.0f, 0.0f, 0.0f }
            };
            // 바닥을 알리는 쪽보다 먼저 만든다 — 만든 순서가 아니라 선행 조건이 순서를 정하는지 보려고.
            for ( uint32 index = 0; index < kMoverCount; ++index )
            {
                GameObject* pMover               = _manager.createGameObject( hashed_string( "Mover" ) );
                _arrMoverRoot[index]             = pMover->addComponent<SceneComponent>();
                InterpToMovementComponent* pPath = pMover->addComponent<InterpToMovementComponent>();
                pPath->setPath( listWaypoint, sw::Duration::fromSeconds( 1000 ), LoopMode::Loop );
            }
            _pSource = _manager.createGameObject( hashed_string( "NetPawn" ) )->addComponent<ServerTickSourceTestComponent>();
            _manager.beginPlay();
        }

        /** @brief 서버 틱 @p serverTick 의 바닥 x 입니다. */
        static float32 computeExpectedX( uint32 serverTick )
        {
            const vector<float3> listWaypoint{
                float3{ 1000.0f, 0.0f, 0.0f }
            };
            const float64 seconds = static_cast<float64>( serverTick ) * static_cast<float64>( constant::time::kDefaultFixedStepSeconds );
            return InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 1000.0 ), LoopMode::Loop, seconds )._x;
        }
    };
} // namespace

/** @brief [InterpToMovementTest] 바닥은 같은 프레임에 알린 서버 틱의 자리에 선다 — 알리는 차이가 프레임마다 바뀌어 한 프레임 늦으면 어긋난다 */
SW_TEST_CASE( InterpToMovementTest, ReadsServerTickPublishedThisFrame )
{
    TickedMoverOrderFixture fixture;
    // 첫 프레임에 바닥이 선행 조건을 건다(틱 중 등록은 틱 뒤에 든다). 그 뒤 프레임부터 순서가 맞아야 한다.
    fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );
    for ( uint32 frame = 0; frame < 4; ++frame )
    {
        fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );
        const float32 expectedX = TickedMoverOrderFixture::computeExpectedX( fixture._pSource->_lastServerTick );
        for ( const SceneComponent* pRoot : fixture._arrMoverRoot )
        {
            SW_EXPECT_NEAR( expectedX, pRoot->getWorldPosition()._x, 1.0e-4f );
        }
    }
}

/** @brief [InterpToMovementTest] 폰 · 조종자가 없는 씬에서도 바닥이 조종 시스템을 쥐어 틱이 흐른다 */
SW_TEST_CASE( InterpToMovementTest, HoldsTheControlTickWithoutAnyPawn )
{
    GameObjectManager manager;
    GameObject*       pMover = manager.createGameObject( hashed_string( "Mover" ) );
    (void)pMover->addComponent<SceneComponent>();
    (void)pMover->addComponent<InterpToMovementComponent>();
    SW_EXPECT_TRUE( ControlSystem::find( manager ) != nullptr );
}

/** @brief [InterpToMovementTest] 서버 틱을 알리는 쪽이 없으면 바닥은 조종 틱의 자리에 선다(차이 0) */
SW_TEST_CASE( InterpToMovementTest, WithoutSourceFollowsControlTick )
{
    GameObjectManager manager;
    ControlSystem&    control = ControlSystem::getOrCreate( manager );
    GameObject*       pMover  = manager.createGameObject( hashed_string( "Mover" ) );
    SceneComponent*   pRoot   = pMover->addComponent<SceneComponent>();
    pMover->addComponent<InterpToMovementComponent>()->setPath( vector<float3>{
                                                                    float3{ 1000.0f, 0.0f, 0.0f }
    },
                                                                sw::Duration::fromSeconds( 1000 ), LoopMode::Loop );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( control.getServerTick() == control.getTick() );
    SW_EXPECT_NEAR( TickedMoverOrderFixture::computeExpectedX( control.getTick() ), pRoot->getWorldPosition()._x, 1.0e-4f );
}

/** @brief [InterpToMovementTest] 리플레이 키는 서버 월드의 시계를 싣는다 — 씬이 열린 뒤 흐른 틱이 다른 실행에서 되돌려도 바닥이 읽는 틱이 기록과 같다 */
SW_TEST_CASE( InterpToMovementTest, ReplayKeyRestoresTheServerClock )
{
    constexpr GameSeconds     kFrame{ 1.0f / 60.0f };
    GameObjectManager         recordedManager;
    SceneNetLinkTestBinding   recordedLink{ recordedManager, NetPeerRole::Server };
    SceneNetContextSubsystem& recorded = recordedManager.getSubsystem<SceneNetContextSubsystem>();
    for ( uint32 frame = 0; frame < 15; ++frame )
    {
        recorded.update( kFrame );
    }
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.writeSimulationState( bytes ) );

    GameObjectManager         replayedManager;
    SceneNetLinkTestBinding   replayedLink{ replayedManager, NetPeerRole::Server };
    SceneNetContextSubsystem& replayed = replayedManager.getSubsystem<SceneNetContextSubsystem>();
    replayed.update( kFrame );
    SW_EXPECT_TRUE( replayed.getServerTick() != recorded.getServerTick() );
    const unordered_map<uint64, uint64> mapObjectID;
    SW_REQUIRE_TRUE( replayed.restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    SW_EXPECT_EQUAL( recorded.getServerTick(), replayed.getServerTick() );
    recorded.update( kFrame );
    replayed.update( kFrame );
    SW_EXPECT_EQUAL( recorded.getServerTick(), replayed.getServerTick() );
}

/** @brief [InterpToMovementTest] 왕복은 끝에서 되돌아오고 같은 시각이면 같은 자리다(틱의 순수 함수) */
SW_TEST_CASE( InterpToMovementTest, PingPongGoesBackFromTheEnd )
{
    const vector<float3> listWaypoint{
        float3{ 6.0f, 0.0f, 0.0f }
    };
    SW_EXPECT_NEAR( 0.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::PingPong, 0.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 3.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::PingPong, 1.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 3.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::PingPong, 3.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 3.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::PingPong, 5.0 )._x, 1.0e-4f ); // 한 바퀴(4 초) 뒤
}

/** @brief [InterpToMovementTest] Once 는 마지막 경유점에 머물고, 시각이 음수여도 시작 자리에 선다 */
SW_TEST_CASE( InterpToMovementTest, OnceStaysAtTheLastWaypoint )
{
    const vector<float3> listWaypoint{
        float3{ 6.0f, 0.0f, 0.0f }
    };
    SW_EXPECT_NEAR( 3.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::Once, 1.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 6.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::Once, 2.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 6.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::Once, 9.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::Once, -1.0 )._x, 1.0e-4f );
}

/** @brief [InterpToMovementTest] 고리는 끝에서 시작으로 한 구간 더 가고, 경유점이 없으면 움직이지 않는다 */
SW_TEST_CASE( InterpToMovementTest, LoopClosesAndEmptyPathStays )
{
    const vector<float3> listWaypoint{
        float3{2.0f, 0.0f, 0.0f},
        float3{2.0f, 0.0f, 2.0f}
    };
    SW_EXPECT_NEAR( 2.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 1.0 ), LoopMode::Loop, 1.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 2.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 1.0 ), LoopMode::Loop, 2.0 )._z, 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 1.0 ), LoopMode::Loop, 2.5 )._z, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 1.0 ), LoopMode::Loop, 3.0 )._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, InterpToMovementComponentTestAccess::computeOffset( vector<float3>{}, Duration::fromSeconds( 1.0 ), LoopMode::Loop, 1.0 )._x, 1.0e-4f );
}

/** @brief [InterpToMovementTest] 큰 회전 빠르기 · 짧은 구간 · NaN 시각은 주기 몫을 int64 로 넘기지 않고 처음 자세(0)가 된다 */
SW_TEST_CASE( InterpToMovementTest, HugePeriodCountsAndNaNSecondsStayAtTheStart )
{
    SW_EXPECT_NEAR( 1.0f, InterpToMovementComponentTestAccess::computeTurn( Radians::fromRadians( 1.0f ), 1.0 ), 1.0e-6f );
    SW_EXPECT_EQUAL( 0.0f, InterpToMovementComponentTestAccess::computeTurn( Radians::fromRadians( 1.0e30f ), 1.0e6 ) );
    const float64 nan = std::numeric_limits<float64>::quiet_NaN();
    SW_EXPECT_EQUAL( 0.0f, InterpToMovementComponentTestAccess::computeTurn( Radians::fromRadians( 1.0f ), nan ) );
    const vector<float3> listWaypoint{
        float3{ 6.0f, 0.0f, 0.0f }
    };
    SW_EXPECT_EQUAL( 0.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::Once, nan )._x );
    SW_EXPECT_EQUAL( 0.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::Loop, nan )._x );
    SW_EXPECT_EQUAL( 0.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromSeconds( 2.0 ), LoopMode::PingPong, nan )._x );
    // 1 ns 구간에 1e12 초면 주기 몫이 2^53 을 넘는다.
    SW_EXPECT_EQUAL( 0.0f, InterpToMovementComponentTestAccess::computeOffset( listWaypoint, Duration::fromNanoseconds( 1 ), LoopMode::Loop, 1.0e12 )._x );
}

/** @brief [InterpToMovementTest] 월드 원점을 옮겨도 바닥은 같은 절대 자리를 지난다 — 시작 자리를 절대로 든다 */
SW_TEST_CASE( InterpToMovementTest, PathStaysAtItsAbsolutePlaceAfterOriginShift )
{
    Scene              scene{ "Mover" };
    GameObjectManager& manager = *scene.getObjectManager();
    GameObject*        pMover  = manager.createGameObject( hashed_string( "Mover" ) );
    SceneComponent*    pRoot   = pMover->addComponent<SceneComponent>();
    pRoot->setLocalPosition( float3{ 10.0f, 0.0f, 0.0f } );
    InterpToMovementComponent* pPath = pMover->addComponent<InterpToMovementComponent>();
    pPath->setPath(
        vector<float3>{
            float3{ 1000.0f, 0.0f, 0.0f }
    },
        sw::Duration::fromSeconds( 1000 ), LoopMode::Loop );
    manager.beginPlay();
    constexpr uint32 kTick   = 60;
    const float64    seconds = static_cast<float64>( kTick ) * static_cast<float64>( constant::time::kDefaultFixedStepSeconds );
    pPath->applySeconds( seconds );
    const float32 absoluteX = pRoot->getWorldPosition()._x;
    SW_EXPECT_NEAR( 10.0f + TickedMoverOrderFixture::computeExpectedX( kTick ), absoluteX, 1.0e-4f );

    SW_REQUIRE_TRUE( scene.shiftWorldOrigin( double3{ 100.0, 0.0, 0.0 } ) );
    pPath->applySeconds( seconds );
    SW_EXPECT_NEAR( absoluteX - 100.0f, pRoot->getWorldPosition()._x, 1.0e-3f );
}

SW_TEST_FILE_END()

#include "TestInterpToMovement.cpp.gen.inl"
