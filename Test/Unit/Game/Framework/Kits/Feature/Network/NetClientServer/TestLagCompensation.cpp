#include "pch.h"

#include "Core/Math/Ray.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/LagCompensationHistory.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLagCompensation )

using namespace sw;

namespace
{
    struct LagCompensationTestUtil
    {
        static constexpr uint32 kWalkerID = 7;

        /** @brief 틱 0 ~ 9 동안 틱마다 X 로 1 씩 걷는 구 하나의 기록입니다. */
        static void recordWalker( LagCompensationHistory& history, float32 radius, float32 height )
        {
            for ( uint32 tick = 0; tick < 10; ++tick )
            {
                vector<LagRecord> listRecord;
                LagRecord&        record = listRecord.emplace_back();
                record._position         = float3{ static_cast<float32>( tick ), 0.0f, 10.0f };
                record._radius           = radius;
                record._height           = height;
                record._netObjectID      = kWalkerID;
                history.record( tick, listRecord );
            }
        }

        /** @brief 그 시각으로 되감은 몸 중 광선이 처음 닿는 몸의 id 입니다. 없으면 0 이고 @p outDistance 는 @p maxDistance 입니다. */
        static uint32 raycastAt( const LagCompensationHistory& history, float64 tick, const float3& origin, const float3& direction, float32 maxDistance, uint32 ignoreNetObjectID, float32& outDistance )
        {
            vector<LagRecord> listPast;
            history.collectAt( tick, ignoreNetObjectID, listPast );
            const Ray ray{ origin, direction };
            uint32    bestID = 0;
            outDistance      = maxDistance;
            for ( const LagRecord& past : listPast )
            {
                float32 hitDistance = 0.0f;
                if ( LagCompensationHistory::intersectBody( past, ray, hitDistance ) && hitDistance < outDistance )
                {
                    outDistance = hitDistance;
                    bestID      = past._netObjectID;
                }
            }
            return bestID;
        }

        /** @brief 그 시각으로 되감은 몸 중 선분이 닿은 몸의 id 를 @p outListNetObjectID 뒤에 붙입니다. */
        static void collectTouchedAt( const LagCompensationHistory& history, float64 tick, const float3& start, const float3& end, float32 radius, uint32 ignoreNetObjectID, vector<uint32>& outListNetObjectID )
        {
            vector<LagRecord> listPast;
            history.collectAt( tick, ignoreNetObjectID, listPast );
            LagCompensationHistory::collectTouched( listPast, start, end, radius, outListNetObjectID );
        }
    };
} // namespace

/** @brief [LagCompensationTest] 소수 틱은 앞뒤 틱 사이를 보간하고, 기억 범위 밖은 가장 가까운 끝 틱이다. */
SW_TEST_CASE( LagCompensationTest, SampleInterpolatesAndClampsToTheRememberedRange )
{
    LagCompensationHistory history( 4 );
    LagCompensationTestUtil::recordWalker( history, 0.5f, 0.0f );
    LagRecord record;
    SW_REQUIRE_TRUE( history.trySampleAt( 7.5f, LagCompensationTestUtil::kWalkerID, record ) );
    SW_EXPECT_NEAR( 7.5f, record._position._x, 1e-4f );
    // 네 틱만 기억한다 — 틱 6 이 가장 오래된 틱이다.
    SW_REQUIRE_TRUE( history.trySampleAt( 1.0f, LagCompensationTestUtil::kWalkerID, record ) );
    SW_EXPECT_NEAR( 6.0f, record._position._x, 1e-4f );
    SW_REQUIRE_TRUE( history.trySampleAt( 100.0f, LagCompensationTestUtil::kWalkerID, record ) );
    SW_EXPECT_NEAR( 9.0f, record._position._x, 1e-4f );
    SW_EXPECT_FALSE( history.trySampleAt( 8.0f, 99, record ) );
}

/** @brief [LagCompensationTest] 지금은 비켜 있어도 보던 시각의 자리를 쏘면 맞고, 지금 자리를 쏘면 맞지 않는다. */
SW_TEST_CASE( LagCompensationTest, RaycastHitsTheRewoundBodyNotTheCurrentOne )
{
    LagCompensationHistory history( 16 );
    LagCompensationTestUtil::recordWalker( history, 0.5f, 0.0f );
    const float3 forward{ 0.0f, 0.0f, 1.0f };
    float32      distance = 0.0f;

    SW_EXPECT_EQUAL( LagCompensationTestUtil::kWalkerID, LagCompensationTestUtil::raycastAt( history,4.0f, float3{ 4.0f, 0.0f, 0.0f }, forward, 100.0f, 0, distance ) );
    SW_EXPECT_NEAR( 9.5f, distance, 1e-3f );
    SW_EXPECT_EQUAL( 0u, LagCompensationTestUtil::raycastAt( history,4.0f, float3{ 9.0f, 0.0f, 0.0f }, forward, 100.0f, 0, distance ) );
    SW_EXPECT_NEAR( 100.0f, distance, 1e-3f );
    SW_EXPECT_EQUAL( LagCompensationTestUtil::kWalkerID, LagCompensationTestUtil::raycastAt( history,9.0f, float3{ 9.0f, 0.0f, 0.0f }, forward, 100.0f, 0, distance ) );
}

/** @brief [LagCompensationTest] 거리 안의 가까운 몸이 답이고, 빼라는 몸과 사거리 밖은 맞지 않는다. */
SW_TEST_CASE( LagCompensationTest, RaycastTakesTheNearestAndHonoursIgnoreAndRange )
{
    LagCompensationHistory history( 4 );
    vector<LagRecord>      listRecord;
    listRecord.push_back( LagRecord{
        float3{ 0.0f, 0.0f, 10.0f },
        0.5f, 0.0f, 1
    } );
    listRecord.push_back( LagRecord{
        float3{ 0.0f, 0.0f, 5.0f },
        0.5f, 0.0f, 2
    } );
    history.record( 0, listRecord );
    const float3 origin{ 0.0f, 0.0f, 0.0f };
    const float3 forward{ 0.0f, 0.0f, 1.0f };
    float32      distance = 0.0f;
    SW_EXPECT_EQUAL( 2u, LagCompensationTestUtil::raycastAt( history,0.0f, origin, forward, 100.0f, 0, distance ) );
    SW_EXPECT_EQUAL( 1u, LagCompensationTestUtil::raycastAt( history,0.0f, origin, forward, 100.0f, 2, distance ) );
    SW_EXPECT_EQUAL( 0u, LagCompensationTestUtil::raycastAt( history,0.0f, origin, forward, 4.0f, 0, distance ) );
}

/** @brief [LagCompensationTest] 몸은 발에서 높이까지의 세로 캡슐이다 — 옆면 · 머리 위 · 발아래를 가른다. */
SW_TEST_CASE( LagCompensationTest, BodyIsAVerticalCapsule )
{
    LagCompensationHistory history( 4 );
    vector<LagRecord>      listRecord;
    listRecord.push_back( LagRecord{
        float3{ 0.0f, 0.0f, 10.0f },
        0.5f, 2.0f, 1
    } );
    history.record( 0, listRecord );
    const float3 forward{ 0.0f, 0.0f, 1.0f };
    float32      distance = 0.0f;
    // 가슴 높이는 옆면이다.
    SW_EXPECT_EQUAL( 1u, LagCompensationTestUtil::raycastAt( history,0.0f, float3{ 0.0f, 1.0f, 0.0f }, forward, 100.0f, 0, distance ) );
    SW_EXPECT_NEAR( 9.5f, distance, 1e-3f );
    // 꼭대기 근처는 위 반구다 — 옆면보다 멀다.
    SW_EXPECT_EQUAL( 1u, LagCompensationTestUtil::raycastAt( history,0.0f, float3{ 0.0f, 1.9f, 0.0f }, forward, 100.0f, 0, distance ) );
    SW_EXPECT_TRUE( distance > 9.5f );
    // 머리 위와 옆으로 비켜난 광선은 맞지 않는다.
    SW_EXPECT_EQUAL( 0u, LagCompensationTestUtil::raycastAt( history,0.0f, float3{ 0.0f, 2.1f, 0.0f }, forward, 100.0f, 0, distance ) );
    SW_EXPECT_EQUAL( 0u, LagCompensationTestUtil::raycastAt( history,0.0f, float3{ 0.6f, 1.0f, 0.0f }, forward, 100.0f, 0, distance ) );
    // 위에서 곧장 내려오는 광선(원기둥과 평행)은 위 반구에 닿는다.
    SW_EXPECT_EQUAL( 1u, LagCompensationTestUtil::raycastAt( history,0.0f, float3{ 0.0f, 5.0f, 10.0f }, float3{ 0.0f, -1.0f, 0.0f }, 100.0f, 0, distance ) );
    SW_EXPECT_NEAR( 3.0f, distance, 1e-3f );
    // 몸 안(원기둥 부분)에서 아래로 쏜 광선은 그 몸을 맞히지 않는다 — 옛 구현은 옆면을 건너뛰고 아래 반구에 0.2 거리로 맞았다.
    SW_EXPECT_EQUAL( 0u, LagCompensationTestUtil::raycastAt( history,0.0f, float3{ 0.0f, 1.2f, 10.0f }, float3{ 0.0f, -1.0f, 0.0f }, 100.0f, 0, distance ) );
}

/** @brief [LagCompensationTest] 두꺼운 선분은 보던 시각의 캡슐에 닿은 몸을 모두 모은다 — 몸 안에서 시작해도 닿고, 지금 자리 · 빼라는 몸 · 두께 밖은 닿지 않는다. */
SW_TEST_CASE( LagCompensationTest, ThickSegmentCollectsEveryRewoundBodyItTouches )
{
    LagCompensationHistory history( 16 );
    LagCompensationTestUtil::recordWalker( history, 0.5f, 2.0f ); // 틱 n 에 (n, 0, 10)
    vector<uint32> listTouched;
    LagCompensationTestUtil::collectTouchedAt( history,4.0f, float3{ 3.0f, 1.0f, 10.0f }, float3{ 3.4f, 1.0f, 10.0f }, 0.15f, 0, listTouched ); // 옆에서 0.6 + 두께
    SW_REQUIRE_EQUAL( size_t{ 1 }, listTouched.size() );
    SW_EXPECT_EQUAL( LagCompensationTestUtil::kWalkerID, listTouched[0] );
    LagCompensationTestUtil::collectTouchedAt( history,4.0f, float3{ 4.0f, 1.0f, 10.0f }, float3{ 4.0f, 1.0f, 12.0f }, 0.1f, 0, listTouched ); // 몸 안에서 시작한다
    SW_EXPECT_EQUAL( size_t{ 2 }, listTouched.size() );
    LagCompensationTestUtil::collectTouchedAt( history,9.0f, float3{ 3.0f, 1.0f, 10.0f }, float3{ 3.4f, 1.0f, 10.0f }, 0.15f, 0, listTouched );                                  // 지금은 비켜 있다
    LagCompensationTestUtil::collectTouchedAt( history,4.0f, float3{ 3.0f, 1.0f, 10.0f }, float3{ 3.4f, 1.0f, 10.0f }, 0.05f, 0, listTouched );                                  // 두께가 모자란다
    LagCompensationTestUtil::collectTouchedAt( history,4.0f, float3{ 3.0f, 2.5f, 10.0f }, float3{ 5.0f, 2.5f, 10.0f }, 0.15f, 0, listTouched );                                  // 머리 위로 지난다
    LagCompensationTestUtil::collectTouchedAt( history,4.0f, float3{ 3.0f, 1.0f, 10.0f }, float3{ 5.0f, 1.0f, 10.0f }, 0.15f, LagCompensationTestUtil::kWalkerID, listTouched ); // 빼라는 몸
    SW_EXPECT_EQUAL( size_t{ 2 }, listTouched.size() );
    LagCompensationTestUtil::collectTouchedAt( history,4.0f, float3{ 4.0f, 1.0f, 9.2f }, float3{ 4.0f, 1.0f, 9.2f }, 0.4f, 0, listTouched ); // 점(움직이지 않은 칼날)
    SW_EXPECT_EQUAL( size_t{ 3 }, listTouched.size() );
}

/** @brief [LagCompensationTest] 쓰러진 틱 뒤 · 생기기 전의 시각에는 그 몸이 없고, 순간 이동 사이는 잇지 않는다 — 클라이언트 화면과 같은 규칙이다. */
SW_TEST_CASE( LagCompensationTest, AbsentAndTeleportedBodiesFollowTheDisplayRule )
{
    LagCompensationHistory  history( 16 );
    const vector<LagRecord> listNobody;
    vector<LagRecord>       listBody;
    LagRecord&              body = listBody.emplace_back();
    body._position               = float3{ 0.0f, 0.0f, 10.0f };
    body._netObjectID            = 1;
    history.record( 0, listNobody ); // 틱 1 에 생겨난다
    history.record( 1, listBody );
    history.record( 2, listBody );
    body._position      = float3{ 50.0f, 0.0f, 10.0f };
    body._teleportCount = 1;
    history.record( 3, listBody );   // 다시 태어났다
    history.record( 4, listNobody ); // 쓰러졌다
    LagRecord record;
    SW_EXPECT_FALSE( history.trySampleAt( 0.5, 1, record ) );
    SW_REQUIRE_TRUE( history.trySampleAt( 2.5, 1, record ) );
    SW_EXPECT_NEAR( 0.0f, record._position._x, 1e-4f ); // 25 m 의 허공이 아니다
    SW_REQUIRE_TRUE( history.trySampleAt( 3.5, 1, record ) );
    SW_EXPECT_NEAR( 50.0f, record._position._x, 1e-4f ); // 화면에는 아직 서 있다
    SW_EXPECT_FALSE( history.trySampleAt( 4.0, 1, record ) );
    vector<LagRecord> listPast;
    history.collectAt( 3.5, 0, listPast );
    SW_EXPECT_TRUE( listPast.empty() ); // 지금 쓰러진 몸은 맞지 않는다
}

/** @brief [LagCompensationTest] 앞뒤 틱의 몸 순서가 달라도(몸이 생기거나 순서가 뒤집힘) 같은 id 끼리 보간한다. */
SW_TEST_CASE( LagCompensationTest, CollectAtMatchesBodiesByIDWhenFrameOrderDiffers )
{
    LagCompensationHistory history( 4 );
    const auto             makeBody = []( uint32 id, float32 x ) {
        LagRecord record;
        record._position    = float3{ x, 0.0f, 0.0f };
        record._netObjectID = id;
        return record;
    };
    vector<LagRecord> listFrame;
    listFrame.push_back( makeBody( 1, 0.0f ) );
    listFrame.push_back( makeBody( 2, 10.0f ) );
    history.record( 0, listFrame );
    listFrame.clear();
    listFrame.push_back( makeBody( 3, 5.0f ) );
    listFrame.push_back( makeBody( 2, 12.0f ) );
    listFrame.push_back( makeBody( 1, 2.0f ) ); // 3 이 새로 생겼고 1 · 2 의 순서가 뒤집혔다
    history.record( 1, listFrame );
    vector<LagRecord> listPast;
    history.collectAt( 0.5, 0, listPast );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPast.size() ); // 3 은 틱 1 에 생겨 틱 0.5 에는 없다
    SW_EXPECT_EQUAL( 2u, listPast[0]._netObjectID );
    SW_EXPECT_NEAR( 11.0f, listPast[0]._position._x, 1e-4f );
    SW_EXPECT_EQUAL( 1u, listPast[1]._netObjectID );
    SW_EXPECT_NEAR( 1.0f, listPast[1]._position._x, 1e-4f );
}

/** @brief [LagCompensationTest] 히트박스 바디는 자세까지 되감는다 — 과거 자세의 바디를 쏜 광선이 지금 자세의 바디를 같은 자리로 쏜다. */
SW_TEST_CASE( LagCompensationTest, BodyPoseMovesTheRayToTheCurrentBody )
{
    RigidTransform past;
    past._position = float3{ 2.0f, 1.0f, 10.0f };
    past._rotation = quaternion::Identity;
    RigidTransform now;
    now._position = float3{ -3.0f, 1.5f, 8.0f };
    now._rotation = quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, MathUtil::kHalfPi );
    Ray ray;
    ray._origin     = float3{ 2.2f, 1.1f, 0.0f };
    ray._direction  = float3{ 0.0f, 0.0f, 1.0f };
    const Ray moved = ray.moveWithBody( past, now );
    // 바디 로컬에서 본 광선이 같다.
    const float3 pastLocal = float3::transform( ray.getPoint( 10.0f ) - past._position, std::as_const( past )._rotation.inverse() );
    const float3 nowLocal  = float3::transform( moved.getPoint( 10.0f ) - now._position, std::as_const( now )._rotation.inverse() );
    SW_EXPECT_TRUE( float3::getDistance( pastLocal, nowLocal ) < 1e-3f );
    SW_EXPECT_NEAR( 1.0f, moved._direction.getLength(), 1e-4f );
    SW_EXPECT_NEAR( 0.2f, nowLocal._x, 1e-3f );
}

SW_TEST_FILE_END()
