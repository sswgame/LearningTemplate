// BoxCollider2DShapeTest — 2D 박스 콜라이더의 판정 상자(`BoxCollider2DComponent::getWorldShape`)는 반 크기이고 오너의 회전 · 배율을 따른다.
// 돌지 않은 콜라이더는 예전 온 크기 규약과 같은 판정을 내고(데이터는 값 절반으로 옮겼다), 돈 콜라이더는 덮는 축 정렬 상자가 아니라 돈 상자로 판정한다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/BoxCollider2DComponent.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/Scene/Collider2DSweep.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestBoxCollider2DShape )

using namespace sw;

namespace
{
    /** @struct BoxCollider2DComponentTestAccess @brief `BoxCollider2DComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BoxCollider2DComponentTestAccess
    {
        static constexpr const utf8* kGetBounds = "getBounds";

        static void getBounds( const BoxCollider2DComponent& self, float2& outMin, float2& outMax ) { test::ReflectedMethod<void( float2&, float2& )>::call( self, kGetBounds, outMin, outMax ); }
    };

    struct BoxCollider2DShapeTestInternal
    {
        static constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

        static BoxCollider2DComponent* addCollider( GameObjectManager& manager, const utf8* pName, const float3& position, const float2& halfExtents )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            if ( pObject == nullptr )
                return nullptr;
            BoxCollider2DComponent* pCollider = pObject->addComponent<BoxCollider2DComponent>();
            if ( pCollider == nullptr )
                return nullptr;
            pCollider->setLocalPosition( position );
            pCollider->setHalfExtents( halfExtents );
            return pCollider;
        }

        /** @brief 콜라이더 목록과 바디 단계 목록이 모두 @p listExpected 와 같은 차례인지 봅니다. */
        static void expectSceneLists( GameObjectManager& manager, const vector<BoxCollider2DComponent*>& listExpected )
        {
            const ScenePhysicsSubsystem&    physics = manager.getSubsystem<ScenePhysicsSubsystem>();
            const vector<PhysicsComponent*> listExpectedComponent( listExpected.begin(), listExpected.end() );
            SW_EXPECT_TRUE( physics.getCollider2DSweep().getColliders() == listExpected );
            SW_EXPECT_TRUE( physics.getComponents( PhysicsComponentPhase::Body ) == listExpectedComponent );
        }
    };
} // namespace

/**
 * @brief [BoxCollider2DShapeTest] 돌지 않은 콜라이더 — 반 크기 (1, 0.5) · 배율 2 · 오프셋 (1, 0) 의 상자는 예전 온 크기 (2, 1) 과 같은 경계 · 점 · 상자 판정을 낸다.
 *        결함이면 반 크기로 옮긴 데이터의 판정 영역이 두 배가 된다
 */
SW_TEST_CASE( BoxCollider2DShapeTest, UnrotatedHalfExtentsMatchTheFormerFullSize )
{
    using Internal = BoxCollider2DShapeTestInternal;
    GameObjectManager       manager;
    BoxCollider2DComponent* pCollider = Internal::addCollider( manager, "Platform", float3{ 2.0f, 3.0f, 0.0f }, float2{ 1.0f, 0.5f } );
    SW_REQUIRE_NOT_NULL( pCollider );
    pCollider->setOffsetPosition( float2{ 1.0f, 0.0f } );
    pCollider->setLocalScale( float3{ 2.0f, 1.0f, 1.0f } );

    float2 minB{};
    float2 maxB{};
    BoxCollider2DComponentTestAccess::getBounds( *pCollider, minB, maxB );
    // 중심 x 2 + 1 × 2 = 4, 반 크기 (1 × 2, 0.5) — 예전 식 (온 크기 2 × 0.5 × 배율)과 같다.
    SW_EXPECT_NEAR( 2.0f, minB._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 6.0f, maxB._x, Internal::kTolerance );
    SW_EXPECT_NEAR( 2.5f, minB._y, Internal::kTolerance );
    SW_EXPECT_NEAR( 3.5f, maxB._y, Internal::kTolerance );
    SW_EXPECT_TRUE( pCollider->containsPoint( float2{ 5.9f, 3.4f } ) );
    SW_EXPECT_FALSE( pCollider->containsPoint( float2{ 6.1f, 3.0f } ) );
    SW_EXPECT_TRUE( pCollider->overlapsBounds( float2{ 5.5f, 3.4f }, float2{ 7.0f, 5.0f } ) );
    SW_EXPECT_FALSE( pCollider->overlapsBounds( float2{ 6.1f, 0.0f }, float2{ 7.0f, 5.0f } ) );
}

/**
 * @brief [BoxCollider2DShapeTest] 돈 콜라이더 — 45° 돈 가는 막대(반 크기 2 × 0.25)는 막대 위 점을 담고, 덮는 축 정렬 상자의 빈 모서리 점은 담지 않으며, 그 자리의 작은 상자와도 겹치지 않는다.
 *        결함이면 기울인 발판이 큰 정사각형으로 판정돼 닿지 않은 것과 겹친다
 */
SW_TEST_CASE( BoxCollider2DShapeTest, RotatedBoxFollowsTheOwnerRotation )
{
    using Internal = BoxCollider2DShapeTestInternal;
    GameObjectManager       manager;
    BoxCollider2DComponent* pBar = Internal::addCollider( manager, "Bar", float3{ 0.0f, 0.0f, 0.0f }, float2{ 2.0f, 0.25f } );
    SW_REQUIRE_NOT_NULL( pBar );
    pBar->setLocalRotation( float3{ 0.0f, 0.0f, MathUtil::kPi * 0.25f } ); // 롤 = Z 둘레(2D 각)

    const BoxCollider2DComponent::Shape shape = pBar->getWorldShape();
    SW_EXPECT_NEAR( MathUtil::kPi * 0.25f, MathUtil::abs( shape.getAngle() ), Internal::kTolerance );
    // 막대 축 위 한 점(±(1.2, 1.2) 중 하나)은 안이고, 그와 수직인 대각선의 점은 덮는 상자 안이어도 밖이다.
    const bool bAlongPlus  = pBar->containsPoint( float2{ 1.2f, 1.2f } );
    const bool bAlongMinus = pBar->containsPoint( float2{ 1.2f, -1.2f } );
    SW_EXPECT_TRUE( bAlongPlus != bAlongMinus );
    float2 minB{};
    float2 maxB{};
    BoxCollider2DComponentTestAccess::getBounds( *pBar, minB, maxB );
    SW_EXPECT_TRUE( maxB._x > 1.2f && minB._y < -1.2f ); // 두 점 모두 덮는 축 정렬 상자 안이다

    const float2            offAxis = bAlongPlus ? float2{ 1.2f, -1.2f } : float2{ 1.2f, 1.2f };
    BoxCollider2DComponent* pProbe  = Internal::addCollider( manager, "Probe", float3::fromPlanar( offAxis ), float2{ 0.1f, 0.1f } );
    SW_REQUIRE_NOT_NULL( pProbe );
    SW_EXPECT_FALSE( pBar->overlapsBounds( pProbe ) );
    pProbe->setLocalPosition( float3::fromPlanar( offAxis * 0.1f ) ); // 막대 가운데 곁 — 겹친다
    SW_EXPECT_TRUE( pBar->overlapsBounds( pProbe ) );
}

/**
 * @brief [BoxCollider2DShapeTest] 상자 쓸기 — 다가가는 상자는 처음 닿는 비율을, 멀어지는 상자는 없음을, 처음부터 겹친 상자는 0 을 낸다(연속 판정의 상대 운동).
 *        결함이면 빠른 콜라이더가 얇은 상대를 지나치거나 지난 프레임부터 겹친 상대를 두 번 알린다
 */
SW_TEST_CASE( BoxCollider2DShapeTest, SweepFindsTheFirstContactFraction )
{
    using Internal = BoxCollider2DShapeTestInternal;
    BoxCollider2DComponent::Shape mover;
    mover._halfExtents = float2{ 0.5f, 0.5f };
    BoxCollider2DComponent::Shape target;
    target._center      = float2{ 5.0f, 0.0f };
    target._halfExtents = float2{ 0.5f, 0.5f };

    float32 fraction = -1.0f;
    SW_REQUIRE_TRUE( mover.sweep( float2{ 10.0f, 0.0f }, target, fraction ) );
    SW_EXPECT_NEAR( 0.4f, fraction, Internal::kTolerance ); // 오른쪽 변 0.5 + 10 t = 4.5
    SW_EXPECT_FALSE( mover.sweep( float2{ -10.0f, 0.0f }, target, fraction ) );
    SW_EXPECT_FALSE( mover.sweep( float2{ 3.0f, 0.0f }, target, fraction ) ); // 닿기 전에 멈춘다

    target._center = float2{ 0.6f, 0.0f };
    SW_REQUIRE_TRUE( mover.sweep( float2{ 10.0f, 0.0f }, target, fraction ) );
    SW_EXPECT_NEAR( 0.0f, fraction, Internal::kTolerance );
}

/**
 * @brief [BoxCollider2DShapeTest] 씬 물리의 콜라이더 · 바디 목록 차례 — 등록한 차례이고, 하나를 지우면 끝 원소가 그 자리로 온다.
 *        결함이면(주소로 정렬하는 등) 접촉 알림과 바디 만들기 차례가 실행마다 달라져 물리가 결정적이지 않다
 */
SW_TEST_CASE( BoxCollider2DShapeTest, SceneListsFollowRegistrationOrder )
{
    using Internal = BoxCollider2DShapeTestInternal;
    GameObjectManager       manager;
    BoxCollider2DComponent* pFirst  = Internal::addCollider( manager, "First", float3{}, float2{ 0.5f, 0.5f } );
    BoxCollider2DComponent* pSecond = Internal::addCollider( manager, "Second", float3{}, float2{ 0.5f, 0.5f } );
    BoxCollider2DComponent* pThird  = Internal::addCollider( manager, "Third", float3{}, float2{ 0.5f, 0.5f } );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_REQUIRE_NOT_NULL( pThird );
    ScenePhysicsSubsystem&                 physics       = manager.getSubsystem<ScenePhysicsSubsystem>();
    const vector<BoxCollider2DComponent*>& listCollider  = physics.getCollider2DSweep().getColliders();
    const vector<PhysicsComponent*>&       listComponent = physics.getComponents( PhysicsComponentPhase::Body );
    SW_EXPECT_TRUE( ( listCollider == vector<BoxCollider2DComponent*>{ pFirst, pSecond, pThird } ) );
    SW_EXPECT_TRUE( ( listComponent == vector<PhysicsComponent*>{ pFirst, pSecond, pThird } ) );

    SW_REQUIRE_TRUE( pFirst->getOwner().removeComponent( pFirst ) );
    SW_EXPECT_TRUE( ( listCollider == vector<BoxCollider2DComponent*>{ pThird, pSecond } ) );
    SW_EXPECT_TRUE( ( listComponent == vector<PhysicsComponent*>{ pThird, pSecond } ) );
}

/**
 * @brief [BoxCollider2DShapeTest] 빼면 옮겨 온 원소의 자리 번호가 따라간다 — 처음 · 옮겨 온 것 · 끝 · 가운데를 빼고 다시 넣어도 두 목록이 끝 원소 바꿔 빼기의 결과와 같다.
 *        결함이면 낡은 번호로 다음 빼기가 남의 원소를 지우고, 지운 컴포넌트를 목록이 계속 가리킨다
 */
SW_TEST_CASE( BoxCollider2DShapeTest, SceneListSlotsStayValidAcrossRemovals )
{
    using Internal = BoxCollider2DShapeTestInternal;
    GameObjectManager       manager;
    BoxCollider2DComponent* pA = Internal::addCollider( manager, "A", float3{}, float2{ 0.5f, 0.5f } );
    BoxCollider2DComponent* pB = Internal::addCollider( manager, "B", float3{}, float2{ 0.5f, 0.5f } );
    BoxCollider2DComponent* pC = Internal::addCollider( manager, "C", float3{}, float2{ 0.5f, 0.5f } );
    BoxCollider2DComponent* pD = Internal::addCollider( manager, "D", float3{}, float2{ 0.5f, 0.5f } );
    BoxCollider2DComponent* pE = Internal::addCollider( manager, "E", float3{}, float2{ 0.5f, 0.5f } );
    SW_REQUIRE_NOT_NULL( pA );
    SW_REQUIRE_NOT_NULL( pB );
    SW_REQUIRE_NOT_NULL( pC );
    SW_REQUIRE_NOT_NULL( pD );
    SW_REQUIRE_NOT_NULL( pE );

    SW_REQUIRE_TRUE( pA->getOwner().removeComponent( pA ) ); // 처음 — E 가 옮겨 온다
    Internal::expectSceneLists( manager, { pE, pB, pC, pD } );
    SW_REQUIRE_TRUE( pE->getOwner().removeComponent( pE ) ); // 옮겨 온 것 — D 가 옮겨 온다
    Internal::expectSceneLists( manager, { pD, pB, pC } );
    SW_REQUIRE_TRUE( pC->getOwner().removeComponent( pC ) ); // 끝
    Internal::expectSceneLists( manager, { pD, pB } );
    BoxCollider2DComponent* pF = Internal::addCollider( manager, "F", float3{}, float2{ 0.5f, 0.5f } );
    SW_REQUIRE_NOT_NULL( pF );
    Internal::expectSceneLists( manager, { pD, pB, pF } );
    SW_REQUIRE_TRUE( pB->getOwner().removeComponent( pB ) ); // 가운데
    Internal::expectSceneLists( manager, { pD, pF } );
    SW_REQUIRE_TRUE( pF->getOwner().removeComponent( pF ) );
    SW_REQUIRE_TRUE( pD->getOwner().removeComponent( pD ) );
    Internal::expectSceneLists( manager, {} );
}

SW_TEST_FILE_END()
