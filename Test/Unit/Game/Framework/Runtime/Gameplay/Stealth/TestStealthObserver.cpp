#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Stealth/StealthObserverComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Stealth/StealthObserverComponentTestAccess.h"

SW_TEST_FILE_BEGIN( TestStealthObserver )

// StealthObserverTest — 경보 전파가 닿는 범위와 순찰. 씬 없이 돈다.

using namespace sw;

namespace
{
    StealthObserverComponent* makeObserver( GameObjectManager& manager, const utf8* pName, const float3& position )
    {
        GameObject* pObject = manager.createGameObject( hashed_string{ pName } );
        if ( pObject == nullptr || pObject->addComponent<SceneComponent>() == nullptr )
            return nullptr;
        pObject->getPrimarySceneComponent()->setWorldPosition( position );
        return pObject->addComponent<StealthObserverComponent>();
    }
} // namespace

SW_TEST_CASE( StealthObserverTest, AlarmReachesOnlyNearbyWorkingTeammates )
{
    GameObjectManager         manager;
    StealthObserverComponent* pCaller   = makeObserver( manager, "Caller", float3{} );
    StealthObserverComponent* pNear     = makeObserver( manager, "Near", float3{ 5.0f, 0.0f, 0.0f } );
    StealthObserverComponent* pFar      = makeObserver( manager, "Far", float3{ 100.0f, 0.0f, 0.0f } );
    StealthObserverComponent* pStranger = makeObserver( manager, "Stranger", float3{ 0.0f, 0.0f, 5.0f } );
    StealthObserverComponent* pOff      = makeObserver( manager, "Off", float3{ 0.0f, 0.0f, -5.0f } );
    const bool                bGuards   = pCaller != nullptr && pNear != nullptr && pFar != nullptr;
    const bool                bOthers   = pStranger != nullptr && pOff != nullptr;
    SW_REQUIRE_TRUE( bGuards );
    SW_REQUIRE_TRUE( bOthers );
    test::ReflectedFieldRead::write( *pStranger, "_team", int32{ 2 } );
    StealthObserverComponentTestAccess::disable( *pOff );

    test::ReflectedMethod<void( GameObjectManager&, const float3& )>::call( *pCaller, "raiseAlarm", manager, float3{} );
    SW_EXPECT_TRUE( pNear->getAwareness()._stage == AwarenessLevel::Searching );
    SW_EXPECT_TRUE( pFar->getAwareness()._stage == AwarenessLevel::Unaware );
    SW_EXPECT_TRUE( pStranger->getAwareness()._stage == AwarenessLevel::Unaware );
    SW_EXPECT_TRUE( pOff->getAwareness()._stage == AwarenessLevel::Unaware );
}

SW_TEST_CASE( StealthObserverTest, PatrolsToTheOffsetAndBack )
{
    GameObjectManager         manager;
    StealthObserverComponent* pGuard = makeObserver( manager, "Guard", float3{} );
    SW_REQUIRE_NOT_NULL( pGuard );
    test::ReflectedFieldRead::write( *pGuard, "_patrolOffset", float3{ 2.0f, 0.0f, 0.0f } );
    test::ReflectedFieldRead::write( *pGuard, "_moveSpeed", 2.0f );
    test::ReflectedFieldRead::write( *pGuard, "_frameTime", 0.5f ); // 한 걸음에 1 m
    const SceneComponent* pScene = pGuard->getOwner().getPrimarySceneComponent();
    const auto            step   = [pGuard, &manager]()
    { test::ReflectedMethod<void( GameObjectManager& )>::call( *pGuard, "observe", manager ); };

    step();
    step();
    SW_EXPECT_NEAR( 2.0f, pScene->getWorldPosition()._x, MathUtil::kLooseEpsilon );
    step(); // 끝점에 닿았으니 다음 구간으로 넘긴다
    step();
    step();
    SW_EXPECT_NEAR( 0.0f, pScene->getWorldPosition()._x, MathUtil::kLooseEpsilon );
}

SW_TEST_FILE_END()
