#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneSpot.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Scene/SceneSettingsFixture.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestTrafficVehicle )
using namespace sw;

namespace
{
    /** @struct TrafficVehicleComponentTestAccess @brief `TrafficVehicleComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TrafficVehicleComponentTestAccess
    {
        static constexpr const utf8* kIsTaken = "isTaken";

        static bool isTaken( const TrafficVehicleComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsTaken ); }
    };
} // namespace

struct TrafficVehicleTestUtil
{
    static constexpr float32 kFrameSeconds = 1.0f / 30.0f;
    static constexpr float32 kCarLength    = 4.0f;

    /** @brief @p from 에서 @p to 로 곧은 차로입니다. @p pNext 가 있으면 그 차로로 이어집니다. */
    static GameObject* addLane( GameObjectManager& manager, const utf8* pName, const float3& from, const float3& to, const GameObject* pNext )
    {
        GameObject* pLane = manager.createGameObject( hashed_string( pName ) );
        pLane->addComponent<SplineComponent>()->setControlPoints( vector<float3>{ from, to }, SplineType::Linear, false );
        TrafficLaneComponent* pRule = pLane->addComponent<TrafficLaneComponent>();
        if ( pNext != nullptr )
            test::ReflectedFieldRead::edit<vector<GameObjectHandle>>( *pRule, "_listNext" ).push_back( pNext->getHandle() );
        return pLane;
    }

    /** @brief 차체(`KinematicVehicleComponent`)가 없는 차라 늘 차로 위 거리만 진행합니다. */
    static TrafficVehicleComponent* addCar( GameObjectManager& manager, const utf8* pName, const GameObject& lane, const float3& position, float32 distance, float32 speed )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>()->setWorldPosition( position );
        TrafficVehicleComponent* pCar = pObject->addComponent<TrafficVehicleComponent>();
        test::ReflectedFieldRead::write( *pCar, "_lane", lane.getHandle() );
        test::ReflectedFieldRead::write( *pCar, "_distance", distance );
        test::ReflectedFieldRead::write( *pCar, "_desiredSpeed", speed );
        test::ReflectedFieldRead::write( *pCar, "_length", kCarLength );
        return pCar;
    }

    static float32          readDistance( const TrafficVehicleComponent& car ) { return test::ReflectedFieldRead::read<float32>( car, "_distance" ); }
    static GameObjectHandle readLane( const TrafficVehicleComponent& car ) { return test::ReflectedFieldRead::read<GameObjectHandle>( car, "_lane" ); }
};

/** @brief [TrafficVehicleTest] 두 차로에서 나란히 온 차는 한 대씩 합류한다 — 겹치지 않고, 서로 비키다 함께 서지도 않는다 */
SW_TEST_CASE( TrafficVehicleTest, SideBySideCarsMergeOneAtATime )
{
    GameObjectManager manager;
    const GameObject* pMerged = TrafficVehicleTestUtil::addLane( manager, "Merged", float3{}, float3{ 100.0f, 0.0f, 0.0f }, nullptr );
    const GameObject* pWest   = TrafficVehicleTestUtil::addLane( manager, "West", float3{ -40.0f, 0.0f, 0.0f }, float3{}, pMerged );
    const GameObject* pSouth  = TrafficVehicleTestUtil::addLane( manager, "South", float3{ 0.0f, 0.0f, -40.0f }, float3{}, pMerged );

    TrafficVehicleComponent* pFirst  = TrafficVehicleTestUtil::addCar( manager, "First", *pWest, float3{ -40.0f, 0.0f, 0.0f }, 0.0f, 10.0f );
    TrafficVehicleComponent* pSecond = TrafficVehicleTestUtil::addCar( manager, "Second", *pSouth, float3{ 0.0f, 0.0f, -40.0f }, 0.0f, 10.0f );
    manager.beginPlay();

    bool bOverlapped = false;
    for ( int32 frame = 0; frame < 900; ++frame )
    {
        manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
        const bool    bBothMerged = TrafficVehicleTestUtil::readLane( *pFirst ) == pMerged->getHandle() && TrafficVehicleTestUtil::readLane( *pSecond ) == pMerged->getHandle();
        const float32 gap         = MathUtil::abs( TrafficVehicleTestUtil::readDistance( *pFirst ) - TrafficVehicleTestUtil::readDistance( *pSecond ) );
        bOverlapped               = bOverlapped || ( bBothMerged && gap < TrafficVehicleTestUtil::kCarLength );
    }
    SW_EXPECT_FALSE( bOverlapped );
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readLane( *pFirst ) == pMerged->getHandle() );
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readLane( *pSecond ) == pMerged->getHandle() );
}

/** @brief [TrafficVehicleTest] 빠른 차는 느린 앞차 뒤에서 간격을 지키고, 다른 차로의 차는 보지 않는다 */
SW_TEST_CASE( TrafficVehicleTest, FastCarKeepsBehindTheSlowLeader )
{
    GameObjectManager manager;
    const GameObject* pRoad = TrafficVehicleTestUtil::addLane( manager, "Road", float3{}, float3{ 200.0f, 0.0f, 0.0f }, nullptr );
    const GameObject* pSide = TrafficVehicleTestUtil::addLane( manager, "Side", float3{ 0.0f, 0.0f, 3.0f }, float3{ 200.0f, 0.0f, 3.0f }, nullptr );

    TrafficVehicleComponent* pSlow = TrafficVehicleTestUtil::addCar( manager, "Slow", *pRoad, float3{ 30.0f, 0.0f, 0.0f }, 30.0f, 2.0f );
    TrafficVehicleComponent* pFast = TrafficVehicleTestUtil::addCar( manager, "Fast", *pRoad, float3{}, 0.0f, 10.0f );
    TrafficVehicleComponent* pFree = TrafficVehicleTestUtil::addCar( manager, "Free", *pSide, float3{ 0.0f, 0.0f, 3.0f }, 0.0f, 10.0f );
    manager.beginPlay();

    float32 closest = 30.0f;
    for ( int32 frame = 0; frame < 360; ++frame )
    {
        manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
        closest = MathUtil::min( closest, TrafficVehicleTestUtil::readDistance( *pSlow ) - TrafficVehicleTestUtil::readDistance( *pFast ) );
    }
    SW_EXPECT_TRUE( closest >= TrafficVehicleTestUtil::kCarLength );
    SW_EXPECT_TRUE( closest < 10.0f ); // 따라붙기는 했다
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readDistance( *pFree ) > TrafficVehicleTestUtil::readDistance( *pSlow ) );
}

/** @brief [TrafficVehicleTest] 실행 중에 차로에 올린 차는 그 자리에서 달리고, 세워 두면 그 자리에서 뒤차를 막는다 */
SW_TEST_CASE( TrafficVehicleTest, PlacedCarBlocksTheRoadWhileStopped )
{
    GameObjectManager manager;
    const GameObject* pRoad  = TrafficVehicleTestUtil::addLane( manager, "Road", float3{}, float3{ 200.0f, 0.0f, 0.0f }, nullptr );
    const GameObject* pEmpty = manager.createGameObject( hashed_string( "Empty" ) );

    TrafficVehicleComponent* pBlock = TrafficVehicleTestUtil::addCar( manager, "Block", *pEmpty, float3{}, 0.0f, 10.0f );
    TrafficVehicleComponent* pCar   = TrafficVehicleTestUtil::addCar( manager, "Car", *pRoad, float3{}, 0.0f, 10.0f );
    SW_EXPECT_FALSE( pBlock->placeOnLane( TrafficLaneSpot{ pEmpty->getHandle(), 0.0f, float3{} }, 1 ) ); // 곡선이 없다
    SW_REQUIRE_TRUE( pBlock->placeOnLane( TrafficLaneSpot{ pRoad->getHandle(), 50.0f, float3{} }, 1 ) );
    SW_EXPECT_NEAR( 50.0f, pBlock->getOwner().getPrimarySceneComponent()->getWorldPosition()._x, 0.01f );
    pBlock->setStopped( true );
    manager.beginPlay();
    for ( int32 frame = 0; frame < 450; ++frame )
    {
        manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
    }
    SW_EXPECT_NEAR( 50.0f, TrafficVehicleTestUtil::readDistance( *pBlock ), 0.01f );
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readDistance( *pCar ) > 35.0f );
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readDistance( *pCar ) < 50.0f - TrafficVehicleTestUtil::kCarLength );

    pBlock->setStopped( false );
    for ( int32 frame = 0; frame < 90; ++frame )
    {
        manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
    }
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readDistance( *pBlock ) > 55.0f );
}

/** @brief [TrafficVehicleTest] 운전석에 누가 앉은 차는 차로를 떠나 선다 — 통행 AI 가 운전자와 다투지 않고, 내린 뒤에도 차로로 돌아가지 않는다 */
SW_TEST_CASE( TrafficVehicleTest, CarWithADriverLeavesTheLane )
{
    GameObjectManager manager;
    const GameObject* pRoad  = TrafficVehicleTestUtil::addLane( manager, "Road", float3{}, float3{ 200.0f, 0.0f, 0.0f }, nullptr );
    const GameObject* pThief = manager.createGameObject( hashed_string( "Thief" ) );

    TrafficVehicleComponent* pTaken = TrafficVehicleTestUtil::addCar( manager, "Taken", *pRoad, float3{ 30.0f, 0.0f, 0.0f }, 30.0f, 10.0f );
    TrafficVehicleComponent* pNext  = TrafficVehicleTestUtil::addCar( manager, "Next", *pRoad, float3{}, 0.0f, 10.0f );
    VehicleSeatComponent*    pSeat  = pTaken->getOwner().addComponent<VehicleSeatComponent>();
    pSeat->setDriverSeat( true );
    manager.beginPlay();
    manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
    SW_REQUIRE_FALSE( TrafficVehicleComponentTestAccess::isTaken( *pTaken ) ); // 빈 운전석은 통행을 막지 않는다

    test::ReflectedFieldRead::write( *pSeat, "_occupant", pThief->getHandle() );
    manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
    const float32 takenX = pTaken->getOwner().getPrimarySceneComponent()->getWorldPosition()._x;
    SW_EXPECT_TRUE( TrafficVehicleComponentTestAccess::isTaken( *pTaken ) );
    SW_EXPECT_FALSE( TrafficVehicleTestUtil::readLane( *pTaken ).isValid() );

    test::ReflectedFieldRead::write( *pSeat, "_occupant", GameObjectHandle{} );
    pTaken->getOwner().getPrimarySceneComponent()->setWorldPosition( float3{ takenX, 0.0f, 10.0f } ); // 차로를 비켜 세웠다
    for ( int32 frame = 0; frame < 300; ++frame )
    {
        manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
    }
    SW_EXPECT_NEAR( takenX, pTaken->getOwner().getPrimarySceneComponent()->getWorldPosition()._x, 0.01f );
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readDistance( *pNext ) > 60.0f ); // 비켜난 차와 떠난 차의 옛 거리에 막히지 않는다

    SW_REQUIRE_TRUE( pTaken->placeOnLane( TrafficLaneSpot{ pRoad->getHandle(), 100.0f, float3{} }, 1 ) );
    SW_EXPECT_FALSE( TrafficVehicleComponentTestAccess::isTaken( *pTaken ) );
}

/** @brief [TrafficVehicleTest] 차로에 걸쳐 버려진 차 뒤에는 선다 — 같은 차로에서도, 다음 차로에 있어도 */
SW_TEST_CASE( TrafficVehicleTest, FollowerStopsBehindATakenCarLeftInTheLane )
{
    GameObjectManager manager;
    const GameObject* pFar   = TrafficVehicleTestUtil::addLane( manager, "Far", float3{ 60.0f, 0.0f, 0.0f }, float3{ 200.0f, 0.0f, 0.0f }, nullptr );
    const GameObject* pRoad  = TrafficVehicleTestUtil::addLane( manager, "Road", float3{}, float3{ 60.0f, 0.0f, 0.0f }, pFar );
    const GameObject* pThief = manager.createGameObject( hashed_string( "Thief" ) );

    TrafficVehicleComponent* pTaken    = TrafficVehicleTestUtil::addCar( manager, "Taken", *pRoad, float3{ 40.0f, 0.0f, 0.5f }, 40.0f, 10.0f );
    TrafficVehicleComponent* pFollower = TrafficVehicleTestUtil::addCar( manager, "Follower", *pRoad, float3{}, 0.0f, 10.0f );
    VehicleSeatComponent*    pSeat     = pTaken->getOwner().addComponent<VehicleSeatComponent>();
    pSeat->setDriverSeat( true );
    test::ReflectedFieldRead::write( *pSeat, "_occupant", pThief->getHandle() );
    manager.beginPlay();

    SceneComponent* const pTakenRoot    = pTaken->getOwner().getPrimarySceneComponent();
    SceneComponent* const pFollowerRoot = pFollower->getOwner().getPrimarySceneComponent();
    for ( int32 frame = 0; frame < 450; ++frame )
    {
        manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
    }
    SW_REQUIRE_TRUE( TrafficVehicleComponentTestAccess::isTaken( *pTaken ) );
    SW_EXPECT_TRUE( pFollowerRoot->getWorldPosition()._x > 30.0f );
    SW_EXPECT_TRUE( pFollowerRoot->getWorldPosition()._x < 40.0f - TrafficVehicleTestUtil::kCarLength );

    pTakenRoot->setWorldPosition( float3{ 90.0f, 0.0f, 0.5f } ); // 다음 차로로 옮겨 두고 내렸다
    for ( int32 frame = 0; frame < 450; ++frame )
    {
        manager.update( GameSeconds{ TrafficVehicleTestUtil::kFrameSeconds } );
    }
    SW_EXPECT_TRUE( pFollowerRoot->getWorldPosition()._x > 80.0f );
    SW_EXPECT_TRUE( pFollowerRoot->getWorldPosition()._x < 90.0f - TrafficVehicleTestUtil::kCarLength );
}

/** @brief [TrafficVehicleTest] 프리팹 인스턴스의 덮어쓰기가 적은 차로 노드 id 는 그 노드의 핸들로 풀린다(항구의 `CurbCar`) */
SW_TEST_CASE( TrafficVehicleTest, PrefabOverrideLaneNodeIDResolvesToTheLane )
{
    const test::ScopedScratchDomain domain;
    const string                    prefab( "<Prefab formatVersion=\"0\" name=\"Car\"><GameObject _schemaVersion=\"0\" _name=\"Car\" _bActive=\"true\"><_listComponent>"
                                            "<SceneComponent _localID=\"1\" /><TrafficVehicleComponent _localID=\"2\" /></_listComponent></GameObject></Prefab>" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "car.prefab.xml" ), prefab ).has_value() );
    const string lane( "<node id=\"64\" name=\"Lane\"><GameObject _schemaVersion=\"0\" _name=\"Lane\" _bActive=\"true\"><_listComponent><SceneComponent _localID=\"1\" /></_listComponent></GameObject></node>" );
    StringBuilder<constant::buffer::kMax1024> car;
    car.appendFormat( "<node id=\"65\" name=\"CurbCar\" prefab=\"%#\"><PrefabOverrides><Override key=\"#0000000000000002\"><TrafficVehicleComponent _lane=\"64\" _distance=\"3\" /></Override></PrefabOverrides></node>",
                      test::ScopedScratchDomain::makeID( "car.prefab.xml" ).str() );
    const string scene = test::SceneXMLTestUtil::makeGameObjectsXML( "Curb", { lane, car.view() } );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "curb.scene.xml" ), scene ).has_value() );

    SceneDocument doc{};
    SW_REQUIRE_TRUE( doc.loadFromFile( domain.makeDiskPath( "curb.scene.xml" ) ) );
    Scene instance{ "Curb" };
    SW_REQUIRE_TRUE( instance.instantiate( doc ) );
    GameObjectManager& manager = *instance.getObjectManager();
    const GameObject*  pLane   = manager.findGameObjectByName( hashed_string( "Lane" ) );
    const GameObject*  pCar    = manager.findGameObjectByName( hashed_string( "CurbCar" ) );
    SW_REQUIRE_TRUE( pLane != nullptr && pCar != nullptr );
    const TrafficVehicleComponent* pVehicle = pCar->getComponent<TrafficVehicleComponent>();
    SW_REQUIRE_NOT_NULL( pVehicle );
    SW_EXPECT_TRUE( TrafficVehicleTestUtil::readLane( *pVehicle ) == pLane->getHandle() );
    SW_EXPECT_NEAR( 3.0f, TrafficVehicleTestUtil::readDistance( *pVehicle ), 0.001f );
}

/** @brief [TrafficVehicleTest] 차를 올릴 자리는 가까운 차로에서만 고르고, 앞 자리는 다음 차로로 이어지며, 차가 선 자리는 비지 않았다 */
SW_TEST_CASE( TrafficVehicleTest, LaneSpotsAreFoundAroundAndAhead )
{
    GameObjectManager manager;
    const GameObject* pNext = TrafficVehicleTestUtil::addLane( manager, "Next", float3{ 50.0f, 0.0f, 0.0f }, float3{ 50.0f, 0.0f, 50.0f }, nullptr );
    const GameObject* pRoad = TrafficVehicleTestUtil::addLane( manager, "Road", float3{}, float3{ 50.0f, 0.0f, 0.0f }, pNext );
    (void)TrafficVehicleTestUtil::addLane( manager, "Away", float3{ 0.0f, 0.0f, -200.0f }, float3{ 50.0f, 0.0f, -200.0f }, nullptr );
    manager.beginPlay();

    const float3                    center{ 20.0f, 0.0f, 2.0f };
    const vector<const GameObject*> listLane = TrafficLaneSpot::collectLanes( manager, center, 40.0f );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLane.size() );
    SW_EXPECT_TRUE( listLane[0] == pRoad ); // 가까운 순서
    DeterministicRandom32 random{ 5 };
    for ( int32 index = 0; index < 20; ++index )
    {
        const TrafficLaneSpot spot = TrafficLaneSpot::pickNear( vector<const GameObject*>{ pRoad }, center, 10.0f, random );
        SW_EXPECT_TRUE( 9.9f <= spot._position._x && spot._position._x <= 30.1f );
    }

    const optional<TrafficLaneSpot> ahead = TrafficLaneSpot::findAhead( manager, *pRoad, center, 10.0f );
    SW_REQUIRE_TRUE( ahead.has_value() );
    SW_EXPECT_NEAR( 30.0f, ahead->_position._x, 0.1f );
    const optional<TrafficLaneSpot> turned = TrafficLaneSpot::findAhead( manager, *pRoad, center, 45.0f );
    SW_REQUIRE_TRUE( turned.has_value() );
    SW_EXPECT_TRUE( turned->_lane == pNext->getHandle() );
    SW_EXPECT_NEAR( 15.0f, turned->_position._z, 0.1f );
    SW_EXPECT_FALSE( TrafficLaneSpot::findAhead( manager, *pRoad, center, 100.0f ).has_value() ); // 길이 끝났다

    SW_EXPECT_TRUE( ahead->isClear( manager, 8.0f ) );
    (void)TrafficVehicleTestUtil::addCar( manager, "Car", *pRoad, float3{ 25.0f, 0.0f, 0.0f }, 25.0f, 10.0f );
    SW_EXPECT_FALSE( ahead->isClear( manager, 8.0f ) );
}

SW_TEST_FILE_END()
