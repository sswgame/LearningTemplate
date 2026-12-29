// MinimapTest — 표시가 놓일 자리(보는 쪽이 위, 범위 밖은 가장자리)를 본다(nogpu, 화면 없음).
#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/HUD/HUDControllerComponent.h"
#include "Game/Framework/Client/HUD/MinimapComponent.h"
#include "Game/Framework/Client/HUD/MinimapMarkerComponent.h"
#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMinimap )

using namespace sw;

namespace
{
    /** @struct MinimapComponentTestAccess @brief `MinimapComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MinimapComponentTestAccess
    {
        static constexpr const utf8* kComputePlacement = "computePlacement";

        static MinimapComponent::Placement computePlacement( const float3& center, float32 yaw, float32 range, const float3& target ) { return test::ReflectedMethod<MinimapComponent::Placement( const float3&, float32, float32, const float3& )>::callStatic<MinimapComponent>( kComputePlacement, center, yaw, range, target ); }
    };
} // namespace

/** @brief [MinimapTest] 요 0 이면 +Z 가 위(-Y), +X 가 오른쪽이고, 요 90° 면 +X 가 위다 */
SW_TEST_CASE( MinimapTest, ForwardIsUp )
{
    const float3           center{ 5.0f, 0.0f, 5.0f };
    const MinimapComponent::Placement ahead = MinimapComponentTestAccess::computePlacement( center, 0.0f, 20.0f, float3{ 5.0f, 3.0f, 15.0f } );
    SW_EXPECT_TRUE( ahead._bInRange == SW_TRUE );
    SW_EXPECT_NEAR( 0.0f, ahead._offset._x, 1.0e-3f );
    SW_EXPECT_NEAR( -0.5f, ahead._offset._y, 1.0e-3f );

    const MinimapComponent::Placement right = MinimapComponentTestAccess::computePlacement( center, 0.0f, 20.0f, float3{ 15.0f, 0.0f, 5.0f } );
    SW_EXPECT_NEAR( 0.5f, right._offset._x, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, right._offset._y, 1.0e-3f );

    const MinimapComponent::Placement turned = MinimapComponentTestAccess::computePlacement( center, MathUtil::kHalfPi, 20.0f, float3{ 15.0f, 0.0f, 5.0f } );
    SW_EXPECT_NEAR( 0.0f, turned._offset._x, 1.0e-3f );
    SW_EXPECT_NEAR( -0.5f, turned._offset._y, 1.0e-3f );
}

/** @brief [MinimapTest] 범위 밖은 같은 방향의 가장자리 점이고 범위 밖으로 표시된다 */
SW_TEST_CASE( MinimapTest, OutOfRangeSticksToTheEdge )
{
    const MinimapComponent::Placement placement = MinimapComponentTestAccess::computePlacement( float3{}, 0.0f, 10.0f, float3{ 30.0f, 0.0f, 40.0f } );
    SW_EXPECT_TRUE( placement._bInRange == SW_FALSE );
    SW_EXPECT_NEAR( 0.6f, placement._offset._x, 1.0e-3f );
    SW_EXPECT_NEAR( -0.8f, placement._offset._y, 1.0e-3f );
}

/** @brief [MinimapTest] 빙의를 따라간다 — 다른 폰에 빙의하면 그 폰이 가운데이고, 남의 빙의는 보지 않으며, 놓으면 제 오브젝트로 돌아온다 */
SW_TEST_CASE( MinimapTest, FollowsThePossessedPawn )
{
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );
    GameObjectManager     manager;

    const auto createAt = [&manager]( const utf8* pName, float32 x )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        pObject->addComponent<SceneComponent>()->setWorldPosition( float3{ x, 0.0f, 0.0f } );
        return pObject;
    };
    GameObject* const pPlayer = createAt( "Player", 0.0f );
    pPlayer->addComponent<HUDControllerComponent>();
    MinimapComponent* const       pMinimap = pPlayer->addComponent<MinimapComponent>();
    GameObject* const             pVehicle = createAt( "Vehicle", 15.0f );
    GameObject* const             pOther   = createAt( "Other", -15.0f );
    MinimapMarkerComponent* const pMarker  = createAt( "Marker", 15.0f )->addComponent<MinimapMarkerComponent>();
    manager.beginPlay();
    SW_EXPECT_NEAR( 0.5f, pMinimap->computeMarkerPlacement( *pMarker )._offset._x, 1.0e-3f ); // 기본 범위 30 m

    PossessionChangedEvent event;
    event._previousPawn = pOther->getHandle();
    event._pawn         = pVehicle->getHandle();
    GameEventUtil::send( event ); // 다른 플레이어가 탈것에 탔다
    SW_EXPECT_NEAR( 0.5f, pMinimap->computeMarkerPlacement( *pMarker )._offset._x, 1.0e-3f );

    event._previousPawn = pPlayer->getHandle();
    GameEventUtil::send( event );
    SW_EXPECT_NEAR( 0.0f, pMinimap->computeMarkerPlacement( *pMarker )._offset._x, 1.0e-3f );

    event._previousPawn = pVehicle->getHandle();
    event._pawn         = GameObjectHandle{};
    GameEventUtil::send( event );
    SW_EXPECT_NEAR( 0.5f, pMinimap->computeMarkerPlacement( *pMarker )._offset._x, 1.0e-3f );
    manager.endPlay();
}

SW_TEST_FILE_END()
