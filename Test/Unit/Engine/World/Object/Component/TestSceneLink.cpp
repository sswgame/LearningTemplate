// SceneLinkTest — 링크 경계를 넘는 판정 · 입구 → 출구 변환 · 오브젝트를 넘기는 것(nogpu, 헤드리스).
#include "pch.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/SceneLinkComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSceneLink )

using namespace sw;

namespace
{
    /** @struct SceneLinkComponentTestAccess @brief `SceneLinkComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SceneLinkComponentTestAccess
    {
        static constexpr const utf8* kIsCrossingLocal = "isCrossingLocal";
        static constexpr const utf8* kFindCrossingLocal = "findCrossingLocal";

        static bool              isCrossingLocal( SceneLinkBoundary boundary, const float3& halfExtents, const float3& previous, const float3& current ) { return test::ReflectedMethod<bool( SceneLinkBoundary, const float3&, const float3&, const float3& )>::callStatic<SceneLinkComponent>( kIsCrossingLocal, boundary, halfExtents, previous, current ); }
        static optional<float32> findCrossingLocal( SceneLinkBoundary boundary, const float3& halfExtents, const float3& previous, const float3& current ) { return test::ReflectedMethod<optional<float32>( SceneLinkBoundary, const float3&, const float3&, const float3& )>::callStatic<SceneLinkComponent>( kFindCrossingLocal, boundary, halfExtents, previous, current ); }
    };
} // namespace

/** @brief [SceneLinkTest] 사각형은 앞에서 뒤로, 안을 지난 것만 넘고, 상자는 들고 나는 것이 넘는 것이다 */
SW_TEST_CASE( SceneLinkTest, CrossingDependsOnBoundaryShape )
{
    const float3 half{ 1.0f, 2.0f, 1.0f };
    const float3 front{ 0.0f, 0.0f, 0.5f };
    const float3 behind{ 0.0f, 0.0f, -0.5f };
    SW_EXPECT_TRUE( SceneLinkComponentTestAccess::isCrossingLocal( SceneLinkBoundary::Rectangle, half, front, behind ) );
    SW_EXPECT_FALSE( SceneLinkComponentTestAccess::isCrossingLocal( SceneLinkBoundary::Rectangle, half, behind, front ) );
    SW_EXPECT_FALSE( SceneLinkComponentTestAccess::isCrossingLocal( SceneLinkBoundary::Rectangle, half, float3{ 3.0f, 0.0f, 0.5f }, float3{ 3.0f, 0.0f, -0.5f } ) );

    const float3 outside{ 0.0f, 0.0f, 3.0f };
    SW_EXPECT_TRUE( SceneLinkComponentTestAccess::isCrossingLocal( SceneLinkBoundary::Box, half, outside, front ) );
    SW_EXPECT_TRUE( SceneLinkComponentTestAccess::isCrossingLocal( SceneLinkBoundary::Box, half, front, outside ) );
    SW_EXPECT_FALSE( SceneLinkComponentTestAccess::isCrossingLocal( SceneLinkBoundary::Box, half, front, behind ) );
}

/** @brief [SceneLinkTest] 90도 돌아간 문: 입구 앞으로 들어간 것이 출구 앞으로 나오고 자리 · 방향 · 요가 함께 돈다 */
SW_TEST_CASE( SceneLinkTest, TransformTurnsPositionDirectionAndYaw )
{
    const SceneLinkTransform link = SceneLinkTransform::make( float3{ 0.0f, 0.0f, 5.0f }, quaternion::makeFromYawPitchRoll( MathUtil::kPi, 0.0f, 0.0f ), float3{ 20.0f, 0.0f, 0.0f },
                                                              quaternion::makeFromYawPitchRoll( MathUtil::kHalfPi, 0.0f, 0.0f ), true );
    const float3 position = link.transformPoint( float3{ 0.3f, 0.0f, 5.5f } );
    SW_EXPECT_NEAR( 20.5f, position._x, 1.0e-4f );
    SW_EXPECT_NEAR( -0.3f, position._z, 1.0e-4f );
    const float3 velocity = link.transformDirection( float3{ 0.0f, 0.0f, 3.0f } );
    SW_EXPECT_NEAR( 3.0f, velocity._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, velocity._z, 1.0e-4f );
    SW_EXPECT_NEAR( MathUtil::kHalfPi, link.transformYaw( 0.0f ), 1.0e-3f );
    SW_EXPECT_FALSE( link.isTilted() );
}

/** @brief [SceneLinkTest] 바닥에 눕힌 문으로 떨어진 것은 출구 앞으로 옆으로 나간다 */
SW_TEST_CASE( SceneLinkTest, FloorToWallTurnsFallingIntoForward )
{
    const SceneLinkTransform link = SceneLinkTransform::make( float3{}, quaternion::makeFromYawPitchRoll( 0.0f, -MathUtil::kHalfPi, 0.0f ), float3{ 0.0f, 3.0f, 8.0f },
                                                              quaternion::makeFromYawPitchRoll( MathUtil::kHalfPi, 0.0f, 0.0f ), true );
    const float3 velocity = link.transformDirection( float3{ 0.0f, -7.0f, 0.0f } );
    SW_EXPECT_NEAR( 7.0f, velocity._x, 1.0e-4f );
    SW_EXPECT_NEAR( 0.0f, velocity._y, 1.0e-4f );
    SW_EXPECT_TRUE( link.isTilted() );
}

/** @brief [SceneLinkTest] 넘기기는 뿌리의 자리 · 방향을 바꾸고, 출구가 없으면 아무것도 옮기지 않는다 */
SW_TEST_CASE( SceneLinkTest, TraverseMovesTheRootOnlyWhenThereIsAnExit )
{
    GameObjectManager   manager;
    GameObject*         pEntry = manager.createGameObject( hashed_string( "Entry" ) );
    SceneLinkComponent* pLink  = pEntry->addComponent<SceneLinkComponent>();
    pLink->setLocalPosition( float3{ 0.0f, 0.0f, 5.0f } );
    pLink->setLocalRotation( float3{ 0.0f, MathUtil::kPi, 0.0f } );
    GameObject*     pExit      = manager.createGameObject( hashed_string( "Exit" ) );
    SceneComponent* pExitScene = pExit->addComponent<SceneComponent>();
    pExitScene->setLocalPosition( float3{ 20.0f, 0.0f, 0.0f } );
    pExitScene->setLocalRotation( float3{ 0.0f, MathUtil::kHalfPi, 0.0f } );
    GameObject*     pRider = manager.createGameObject( hashed_string( "Rider" ) );
    SceneComponent* pRoot  = pRider->addComponent<SceneComponent>();
    pRoot->setLocalPosition( float3{ 0.3f, 0.0f, 5.5f } );

    SW_EXPECT_FALSE( pLink->traverse( *pRider ) );
    SW_EXPECT_NEAR( 5.5f, pRoot->getWorldPosition()._z, 1.0e-4f );

    pLink->setDestination( pExit->getHandle() );
    SW_EXPECT_TRUE( pLink->traverse( *pRider ) );
    SW_EXPECT_NEAR( 20.5f, pRoot->getWorldPosition()._x, 1.0e-3f );
    SW_EXPECT_NEAR( -0.3f, pRoot->getWorldPosition()._z, 1.0e-3f );
    SW_EXPECT_NEAR( MathUtil::kHalfPi, pRoot->getLocalRotation()._y, 1.0e-3f );
}

/** @brief [SceneLinkTest] 너머를 채우면 미리 읽을 거리와 함께 여는 · 내리는 거리도 같은 비율로 바뀌고, 다시 채워도 그대로다 */
SW_TEST_CASE( SceneLinkTest, ConnectSeamlessKeepsTheDistanceRatio )
{
    GameObjectManager   manager;
    SceneLinkComponent* pLink = manager.createGameObject( hashed_string( "Door" ) )->addComponent<SceneLinkComponent>();
    SW_EXPECT_TRUE( pLink->isSeeThrough() );
    SceneLinkComponent::OtherSide otherSide;
    otherSide._exitName        = "ShopDoor";
    otherSide._preloadDistance = 15.0f; // 기본 30 의 절반
    otherSide._bSeeThrough     = false;
    for ( int32 repeat = 0; repeat < 2; ++repeat )
    {
        pLink->connectSeamless( otherSide );
        SW_EXPECT_NEAR( 15.0f, test::ReflectedFieldRead::read<float32>( *pLink, "_preloadDistance" ), 1.0e-5f );
        SW_EXPECT_NEAR( 10.0f, test::ReflectedFieldRead::read<float32>( *pLink, "_openDistance" ), 1.0e-5f );
        SW_EXPECT_NEAR( 22.5f, test::ReflectedFieldRead::read<float32>( *pLink, "_releaseDistance" ), 1.0e-5f );
        SW_EXPECT_TRUE( pLink->hasExit() );
        SW_EXPECT_FALSE( pLink->isSeeThrough() );
    }
}

/** @brief [SceneLinkTest] 넘는 자리의 비율: 상자는 들어갈 때 처음 면, 나갈 때 나중 면이다 */
SW_TEST_CASE( SceneLinkTest, CrossingFractionFindsTheBoundaryPoint )
{
    const float3 half{ 1.0f, 2.0f, 1.0f };
    const float3 outside{ 0.0f, 0.0f, 3.0f };
    const float3 inside{ 0.0f, 0.0f, 0.5f };

    const optional<float32> enter = SceneLinkComponentTestAccess::findCrossingLocal( SceneLinkBoundary::Box, half, outside, inside );
    SW_REQUIRE_TRUE( enter.has_value() );
    SW_EXPECT_NEAR( 0.8f, *enter, 1.0e-2f );
    const optional<float32> leave = SceneLinkComponentTestAccess::findCrossingLocal( SceneLinkBoundary::Box, half, inside, outside );
    SW_REQUIRE_TRUE( leave.has_value() );
    SW_EXPECT_NEAR( 0.2f, *leave, 1.0e-2f );
    SW_EXPECT_FALSE( SceneLinkComponentTestAccess::findCrossingLocal( SceneLinkBoundary::Rectangle, half, inside, outside ).has_value() );
}

/** @brief [SceneLinkTest] 열린 문 너머의 점은 문 너머에 곧게 있는 것처럼 보이고, 문 옆으로는 길이 없다 */
SW_TEST_CASE( SceneLinkTest, PathThroughAnOpenDoorLooksStraightBeyondIt )
{
    GameObjectManager   manager;
    SceneLinkComponent* pLink = manager.createGameObject( hashed_string( "Door" ) )->addComponent<SceneLinkComponent>();
    GameObject*         pExit = manager.createGameObject( hashed_string( "Exit" ) );
    pExit->addComponent<SceneComponent>()->setLocalPosition( float3{ 20.0f, 0.0f, 0.0f } );
    pLink->setDestination( pExit->getHandle() );

    const float3 from{ 0.0f, 0.0f, 2.0f };
    const float3 target{ 20.0f, 0.0f, 3.0f }; // 입구 뒤는 출구 앞이다(사각형 링크는 뒤집는다)
    SW_EXPECT_FALSE( SceneLinkComponent::findShortestPath( manager, from, target ).has_value() ); // 닫힌 문

    test::ReflectedFieldRead::write( *pLink, "_state", SceneLinkState::Open );
    const optional<SceneLinkComponent::Path> path = SceneLinkComponent::findShortestPath( manager, from, target );
    SW_REQUIRE_TRUE( path.has_value() );
    SW_EXPECT_NEAR( -3.0f, path->_apparentPosition._z, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, path->_apparentPosition._x, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, path->_entryPoint._z, 1.0e-3f );
    SW_EXPECT_NEAR( 20.0f, path->_exitPoint._x, 1.0e-3f );
    SW_EXPECT_NEAR( 5.0f, path->_length, 1.0e-3f );
    SW_EXPECT_FALSE( SceneLinkComponent::findShortestPath( manager, float3{ 3.0f, 0.0f, 2.0f }, float3{ 17.0f, 0.0f, 3.0f } ).has_value() );
}

SW_TEST_FILE_END()
