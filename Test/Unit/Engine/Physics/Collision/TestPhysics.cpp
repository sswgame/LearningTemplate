#include "pch.h"

#include "Core/Math/AABB.h"

#include "Engine/Physics/Collision/CollisionLayers.h"
#include "Engine/Physics/Collision/PhysicsCastHit.h"
#include "Engine/Physics/Collision/PhysicsContactTracker.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPhysics )

using namespace sw;

SW_TEST_CASE( PhysicsTest, AABBIntersectsAndContains )
{
    AABB box;
    box._min = float3( 0.0f, 0.0f, 0.0f );
    box._max = float3( 2.0f, 2.0f, 2.0f );
    SW_EXPECT_TRUE( box.isValid() );
    SW_EXPECT_TRUE( box.contains( float3( 1.0f, 1.0f, 1.0f ) ) );
    SW_EXPECT_FALSE( box.contains( float3( 3.0f, 1.0f, 1.0f ) ) );

    AABB other;
    other._min = float3( 1.5f, 1.5f, 1.5f );
    other._max = float3( 4.0f, 4.0f, 4.0f );
    SW_EXPECT_TRUE( box.intersects( other ) );

    AABB farBox;
    farBox._min = float3( 10.0f, 10.0f, 10.0f );
    farBox._max = float3( 11.0f, 11.0f, 11.0f );
    SW_EXPECT_FALSE( box.intersects( farBox ) );
}

/**
 * @brief [PhysicsTest] 빈 AABB(`AABB::empty`)의 `getExtents()` 는 무한대 차가 아니라 0 이다
 */
SW_TEST_CASE( PhysicsTest, EmptyAABBHasZeroExtents )
{
    const AABB emptyBox = AABB::empty();
    SW_EXPECT_FALSE( emptyBox.isValid() );

    const float3 extents = emptyBox.getExtents();
    SW_EXPECT_NEAR( 0.0f, extents._x, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, extents._y, 1e-4f );
    SW_EXPECT_NEAR( 0.0f, extents._z, 1e-4f );
}

SW_TEST_CASE( PhysicsTest, CollisionLayersFilter )
{
    CollisionLayers layers;
    SW_EXPECT_TRUE( layers.shouldCollide( 0, 1 ) );

    layers.setLayerCollision( 0, 1, false );
    SW_EXPECT_FALSE( layers.shouldCollide( 0, 1 ) );
    SW_EXPECT_FALSE( layers.shouldCollide( 1, 0 ) );

    AABB a;
    a._min = float3( 0.0f, 0.0f, 0.0f );
    a._max = float3( 1.0f, 1.0f, 1.0f );
    AABB b = a;
    SW_EXPECT_FALSE( isOverlapping( a, 0, b, 1, layers ) );

    layers.setLayerCollision( 0, 1, true );
    SW_EXPECT_TRUE( isOverlapping( a, 0, b, 1, layers ) );
}

/**
 * @brief [PhysicsTest] 질의 필터는 마스크에 켜진 레이어만 받는다 — 기본은 모든 레이어, 32 이상의 레이어 번호는 받지 않는다
 */
SW_TEST_CASE( PhysicsTest, QueryFilterAcceptsOnlyMaskedLayers )
{
    PhysicsQueryFilter filter;
    SW_EXPECT_TRUE( filter.canAcceptLayer( 0 ) );
    SW_EXPECT_TRUE( filter.canAcceptLayer( 31 ) );
    SW_EXPECT_FALSE( filter.canAcceptLayer( 32 ) ); // 마스크 폭 밖

    filter._layerMask = ( 1u << 3 ) | ( 1u << 5 );
    SW_EXPECT_TRUE( filter.canAcceptLayer( 3 ) );
    SW_EXPECT_TRUE( filter.canAcceptLayer( 5 ) );
    SW_EXPECT_FALSE( filter.canAcceptLayer( 4 ) );
    SW_EXPECT_FALSE( filter.canAcceptLayer( 0 ) );
}

/**
 * @brief [PhysicsTest] 여러 닿음 질의는 바디마다 가장 가까운 닿음 하나를 남기고 가까운 순서로 둔다 — 앞 칸(`firstIndex` 앞)은 그대로다
 * @details 컴파운드 바디는 서브 셰이프마다 닿음이 따로 들어와 중복을 지우는 길(erase)을 지난다. 그 뒤 정렬이 erase 앞의 반복자를 다시 쓰면 반복자 세대 단언에 걸렸다(Linux 체인 shooter3d_netauthority).
 */
SW_TEST_CASE( PhysicsTest, KeepNearestPerBodyDropsCompoundDuplicates )
{
    const PhysicsBodyHandle  bodyA = PhysicsBodyHandle::fromPacked( 0x100000001ull );
    const PhysicsBodyHandle  bodyB = PhysicsBodyHandle::fromPacked( 0x100000002ull );
    vector<PhysicsCastHit3D> listHit;
    const auto               add = [&listHit]( PhysicsBodyHandle body, float32 fraction )
    {
        PhysicsCastHit3D hit;
        hit._body     = body;
        hit._fraction = fraction;
        listHit.push_back( hit );
    };
    add( bodyB, 0.9f ); // 앞 칸 — 건드리지 않는다
    add( bodyA, 0.6f );
    add( bodyB, 0.5f );
    add( bodyA, 0.2f );
    add( bodyB, 0.7f );

    SW_REQUIRE_EQUAL( 2u, PhysicsCastHit3D::keepNearestPerBody( listHit, 1 ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listHit.size() );
    SW_EXPECT_NEAR( 0.9f, listHit[0]._fraction, 1e-6f );
    SW_EXPECT_TRUE( listHit[1]._body == bodyA );
    SW_EXPECT_NEAR( 0.2f, listHit[1]._fraction, 1e-6f );
    SW_EXPECT_TRUE( listHit[2]._body == bodyB );
    SW_EXPECT_NEAR( 0.5f, listHit[2]._fraction, 1e-6f );
}

/**
 * @brief [PhysicsTest] 접촉 이벤트는 어느 한쪽이 트리거면 트리거 접촉이다 — 둘 다 아니면 아니다
 */
SW_TEST_CASE( PhysicsTest, ContactEventUsesTriggerWhenEitherSideIsOne )
{
    PhysicsContactEvent3D event;
    SW_EXPECT_FALSE( event.usesTrigger() );
    event._bTriggerB = SW_TRUE;
    SW_EXPECT_TRUE( event.usesTrigger() );
    event._bTriggerB = SW_FALSE;
    event._bTriggerA = SW_TRUE;
    SW_EXPECT_TRUE( event.usesTrigger() );

    PhysicsContactEvent2D event2D;
    SW_EXPECT_FALSE( event2D.usesTrigger() );
    event2D._bTriggerA = SW_TRUE;
    SW_EXPECT_TRUE( event2D.usesTrigger() );
}

/**
 * @brief [PhysicsContactTrackerTest] 지운 바디가 같은 step 간격 안에서 다시 닿으면 끝과 시작을 함께 내고 쌍을 잊지 않는다(감사 S-13 — 예전에는 끝만 내고 잊어 다음 step 부터 접촉이 사라졌다)
 */
SW_TEST_CASE( PhysicsContactTrackerTest, ReenabledBodyGetsEndThenBegin )
{
    PhysicsContactTracker<PhysicsDimension3D> tracker;
    const PhysicsContactBody                  bodyA{ PhysicsBodyHandle::fromPacked( 0x100000001ull ), 1 };
    const PhysicsContactBody                  bodyB{ PhysicsBodyHandle::fromPacked( 0x100000002ull ), 2 };
    vector<PhysicsContactEvent3D>             listEvent;
    tracker.setStayListener( bodyA._userData, true ); // 끝의 유지까지 본다(유지는 opt-in — 감사 S-1)
    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f );
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::Begin );

    const PhysicsBodyHandle removed[] = { bodyA._body };
    tracker.removeBodies( span<const PhysicsBodyHandle>( removed ) );
    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f ); // 같은 핸들이 다시 켜져 닿았다
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::End );
    SW_EXPECT_TRUE( listEvent[1]._phase == PhysicsContactPhase::Begin );
    SW_EXPECT_EQUAL( 1u, tracker.getActivePairCount() );

    listEvent.clear();
    tracker.flushEvents( listEvent ); // 다음 step 은 이어서 닿아 있다
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::Stay );
}

/**
 * @brief [PhysicsContactTrackerTest] 셰이프를 간 바디(`resetSubContacts`)는 새 셰이프가 다시 닿으면 쌍이 이어지고(끝 · 시작 없음), 닿지 않으면 끝난다(감사 S-4)
 * @details 옛 셰이프 쌍 둘이 닿아 있다가 셰이프를 간다 — 백엔드는 옛 셰이프의 끝 알림을 버리고 새 셰이프의 시작만 넣는다.
 */
SW_TEST_CASE( PhysicsContactTrackerTest, ReshapedBodyKeepsTouchingPair )
{
    PhysicsContactTracker<PhysicsDimension2D> tracker;
    const PhysicsContactBody                  bodyA{ PhysicsBodyHandle::fromPacked( 0x100000001ull ), 1 };
    const PhysicsContactBody                  bodyB{ PhysicsBodyHandle::fromPacked( 0x100000002ull ), 2 };
    vector<PhysicsContactEvent2D>             listEvent;
    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f );
    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f ); // 셰이프 쌍 둘
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );

    tracker.resetSubContacts( bodyB._body );
    tracker.beginSubContact( bodyB, bodyA, {}, {}, 0.0f ); // 새 셰이프 하나가 다시 닿았다
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_EXPECT_EQUAL( size_t{ 0 }, listEvent.size() ); // 유지는 듣지 않으니 아무것도 없다
    SW_EXPECT_EQUAL( 1u, tracker.getActivePairCount() );

    tracker.endSubContact( bodyA._body, bodyB._body ); // 새 셰이프 쌍의 끝 하나로 끝난다(옛 쌍 수가 남지 않았다)
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::End );

    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f );
    listEvent.clear();
    tracker.flushEvents( listEvent );
    tracker.resetSubContacts( bodyA._body ); // 셰이프를 갈았는데 새 셰이프가 닿지 않는다
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::End );
    SW_EXPECT_EQUAL( 0u, tracker.getActivePairCount() );
}

/**
 * @brief [PhysicsContactTrackerTest] 잠들어 쉰 셰이프 쌍(`suspendSubContact`)은 끝을 내지 않고, 깨어 다시 닿으면 이어지며, 깨었는데 닿지 않으면 그때 끝난다
 */
SW_TEST_CASE( PhysicsContactTrackerTest, SuspendedPairWaitsForWake )
{
    PhysicsContactTracker<PhysicsDimension3D> tracker;
    const PhysicsContactBody                  bodyA{ PhysicsBodyHandle::fromPacked( 0x100000001ull ), 1 };
    const PhysicsContactBody                  bodyB{ PhysicsBodyHandle::fromPacked( 0x100000002ull ), 2 };
    vector<PhysicsContactEvent3D>             listEvent;
    tracker.setStayListener( bodyA._userData, true );
    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f );
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );

    bool       bAsleep  = true;
    const auto isAsleep = [&bAsleep]( PhysicsBodyHandle, PhysicsBodyHandle )
    { return bAsleep; };
    tracker.suspendSubContact( bodyA._body, bodyB._body ); // 잠들었다
    tracker.resumeSubContacts( isAsleep );
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_EXPECT_EQUAL( size_t{ 0 }, listEvent.size() ); // 끝도 유지도 없다
    SW_EXPECT_EQUAL( 1u, tracker.getActivePairCount() );

    bAsleep = false; // 깨어 다시 닿았다
    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f );
    tracker.resumeSubContacts( isAsleep );
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::Stay );

    bAsleep = true; // 다시 잠들었다가
    tracker.suspendSubContact( bodyA._body, bodyB._body );
    tracker.resumeSubContacts( isAsleep );
    listEvent.clear();
    tracker.flushEvents( listEvent );
    bAsleep = false; // 깨었는데 닿지 않는다
    tracker.resumeSubContacts( isAsleep );
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::End );
    SW_EXPECT_EQUAL( 0u, tracker.getActivePairCount() );
}

/**
 * @brief [PhysicsContactTrackerTest] 유지는 듣는 사용자 값이 낀 쌍만 낸다 — 이미 닿은 쌍도 듣기를 켜고 끄면 다음 step 부터 따른다(감사 S-1)
 * @details A-B(A 가 듣는다)와 C-D(아무도 듣지 않는다)가 함께 닿아 있다. 시작 · 끝은 듣기와 상관없이 늘 나온다.
 */
SW_TEST_CASE( PhysicsContactTrackerTest, StayOnlyForListeners )
{
    PhysicsContactTracker<PhysicsDimension3D> tracker;
    const PhysicsContactBody                  bodyA{ PhysicsBodyHandle::fromPacked( 0x100000001ull ), 1 };
    const PhysicsContactBody                  bodyB{ PhysicsBodyHandle::fromPacked( 0x100000002ull ), 2 };
    const PhysicsContactBody                  bodyC{ PhysicsBodyHandle::fromPacked( 0x100000003ull ), 3 };
    const PhysicsContactBody                  bodyD{ PhysicsBodyHandle::fromPacked( 0x100000004ull ), 4 };
    vector<PhysicsContactEvent3D>             listEvent;
    tracker.setStayListener( bodyA._userData, true );
    tracker.beginSubContact( bodyA, bodyB, {}, {}, 0.0f );
    tracker.beginSubContact( bodyC, bodyD, {}, {}, 0.0f );
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listEvent.size() ); // 시작은 둘 다
    SW_EXPECT_TRUE( tracker.isStayReported( bodyB._body, bodyA._body ) );
    SW_EXPECT_FALSE( tracker.isStayReported( bodyC._body, bodyD._body ) );

    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::Stay );
    SW_EXPECT_TRUE( listEvent[0]._bodyA == bodyA._body );

    tracker.setStayListener( bodyD._userData, true ); // 닿아 있는 C-D 가 듣기 시작한다
    tracker.setStayListener( bodyA._userData, false );
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::Stay );
    SW_EXPECT_TRUE( listEvent[0]._bodyA == bodyC._body );
    SW_EXPECT_FALSE( tracker.isStayReported( bodyA._body, bodyB._body ) );

    tracker.endSubContact( bodyA._body, bodyB._body ); // 듣지 않는 쌍도 끝은 낸다
    listEvent.clear();
    tracker.flushEvents( listEvent );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._phase == PhysicsContactPhase::End );
    SW_EXPECT_TRUE( listEvent[1]._phase == PhysicsContactPhase::Stay );
}

SW_TEST_FILE_END()
