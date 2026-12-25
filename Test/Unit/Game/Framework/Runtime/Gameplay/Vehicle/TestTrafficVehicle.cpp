#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficLaneComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/TrafficVehicleComponent.h"
#include "Game/Framework/Runtime/World/Spline/SplineComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestTrafficVehicle )

struct TrafficVehicleTestUtil
{
    static constexpr float32 kFrameSeconds = 1.0f / 30.0f;
    static constexpr float32 kCarLength    = 4.0f;

    /** @brief @p from 에서 @p to 로 곧은 차로입니다. @p pNext 가 있으면 그 차로로 이어집니다. */
    static GameObject* addLane( GameObjectManager& manager, const utf8* pName, const float3& from, const float3& to, const GameObject* pNext )
    {
        GameObject* pLane = manager.createGameObject( hashed_string( pName ) );
        pLane->addComponent<SplineComponent>()->setControlPoints( vector<float3>{ from, to }, SplineKind::Linear, false );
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

SW_TEST_FILE_END()
