#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureTargeting.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestAdventureTargeting )
using namespace sw;

namespace
{
    /** @struct AdventureTargetingTestAccess @brief `AdventureTargeting` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AdventureTargetingTestAccess
    {
        static constexpr const utf8* kComputeMoveDirection = "computeMoveDirection";

        static float3 computeMoveDirection( const AdventureTargeting& self, const float3& position, const float3& cameraForward, const float2& moveInput ) { return test::ReflectedMethod<float3( const float3&, const float3&, const float2& )>::call( self, kComputeMoveDirection, position, cameraForward, moveInput ); }
    };
} // namespace

// AdventureTargetingTest — Z 주목 상태 기계: 잡기와 평행 주목, 옆걸음과 입력 경계, 회피 시작과 입력 잠금, 무적 시간, 대상 놓침, 이동 방향 변환, 상태 왕복.
// 결함: 버튼을 떼면 진행 중인 회피와 무적이 끊겼다(회피 중 다시 눌러도 상태가 덮였다) · NaN 표적 위치를 받았다. 키트 Game_ActionAdventure(nogpu).

namespace
{
    const sw::float3 kEye{ 0.0f, 0.0f, 0.0f };
    const sw::float3 kForward{ 0.0f, 0.0f, 1.0f };

    constexpr uint64  kTargetFront    = 7;
    constexpr uint64  kTargetRight    = 8;
    constexpr float32 kAimStep        = 0.125f; // 2 의 거듭제곱 분수라 시간 더하기가 정확하다
    constexpr float32 kHoverTolerance = sw::MathUtil::kLooseEpsilon;

    /** @brief 몸놀림 상태입니다(`_state` 는 `PROPERTY( RuntimeState )` 칸). */
    sw::AdventureTargetingState getState( const sw::AdventureTargeting& targeting ) { return sw::test::ReflectedFieldRead::read<sw::AdventureTargetingState>( targeting, "_state" ); }
    /** @brief 잡은 표적입니다(`_selector` 는 `PROPERTY( RuntimeState )` 칸). */
    uint64 getTarget( const sw::AdventureTargeting& targeting ) { return sw::test::ReflectedFieldRead::readReference<sw::LockOnSelector>( targeting, "_selector" ).getTarget(); }

    struct AdventureTargetingTestUtil
    {
        /** @brief 회피 중인지 봅니다. `_evade` 는 `PROPERTY( RuntimeState )` 칸이다. */
        static bool isEvading( const sw::AdventureTargeting& targeting ) { return sw::test::ReflectedFieldRead::readReference<sw::Countdown>( targeting, "_evade" ).isActive(); }

        /** @brief 회피 0.5 초 · 옆 뛰기 0.25 초 · 무적 0.25 초로 시작합니다. */
        static void setUp( sw::AdventureTargeting& targeting )
        {
            sw::AdventureTargetingRules settings;
            settings._deadZone          = 0.3f;
            settings._backflipDuration  = sw::Duration::fromMilliseconds( 500 );
            settings._sideHopDuration   = sw::Duration::fromMilliseconds( 250 );
            settings._evadeInvulnerable = sw::Duration::fromMilliseconds( 250 );
            settings._evadeSpeed        = 4.0f;
            targeting.initialize( settings );
        }

        static sw::vector<sw::LockOnCandidate> makeFrontTarget()
        {
            sw::LockOnCandidate front;
            front._id       = kTargetFront;
            front._position = sw::float3{ 0.0f, 0.0f, 10.0f };
            return { front };
        }

        static sw::vector<sw::LockOnCandidate> makeTwoTargets()
        {
            sw::vector<sw::LockOnCandidate> listCandidate = makeFrontTarget();
            sw::LockOnCandidate             right;
            right._id       = kTargetRight;
            right._position = sw::float3{ 5.0f, 0.0f, 10.0f };
            listCandidate.push_back( right );
            return listCandidate;
        }

        static sw::AdventureTargetingState update( sw::AdventureTargeting& targeting, const sw::vector<sw::LockOnCandidate>& listCandidate, const sw::float2& move = sw::float2{}, bool bJump = false )
        {
            return targeting.update( kEye, listCandidate, move, bJump, sw::GameSeconds{ kAimStep } );
        }
    };
} // namespace

/**
 * @brief [AdventureTargetingTest] 대상이 없으면 평행 주목으로 옆걸음은 되지만 회피는 없고, 떼면 자유로 돌아간다
 */
SW_TEST_CASE( AdventureTargetingTest, ParallelModeHasStrafeButNoDodge )
{
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );
    const sw::vector<sw::LockOnCandidate> listNone;
    SW_EXPECT_FALSE( targeting.press( kEye, kForward, listNone ) );
    SW_EXPECT_TRUE( getState( targeting ) == sw::AdventureTargetingState::Parallel );
    SW_EXPECT_TRUE( targeting.isHeld() );
    SW_EXPECT_FALSE( targeting.hasTarget() );

    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listNone, sw::float2{ 1.0f, 0.0f } ) == sw::AdventureTargetingState::StrafeRight );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listNone, sw::float2{ -1.0f, 0.0f } ) == sw::AdventureTargetingState::StrafeLeft );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listNone, sw::float2{ 1.0f, 0.0f }, true ) == sw::AdventureTargetingState::StrafeRight );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listNone, sw::float2{ 0.0f, -1.0f }, true ) == sw::AdventureTargetingState::Parallel );
    SW_EXPECT_FALSE( AdventureTargetingTestUtil::isEvading( targeting ) );

    targeting.release();
    SW_EXPECT_TRUE( getState( targeting ) == sw::AdventureTargetingState::Free );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listNone, sw::float2{ 1.0f, 0.0f } ) == sw::AdventureTargetingState::Free );
    SW_EXPECT_EQUAL( uint64( 0 ), targeting.cycleTarget( kEye, kForward, listNone, 1 ) );
}

/**
 * @brief [AdventureTargetingTest] 입력 경계: 데드존 값 자체는 입력이 아니고, 옆은 앞뒤보다 커야 하며, 뒤와 옆이 같으면 뒤다. 앞으로 뛰는 것은 회피가 아니다
 */
SW_TEST_CASE( AdventureTargetingTest, InputBoundariesPickTheDodge )
{
    const sw::vector<sw::LockOnCandidate> listTarget = AdventureTargetingTestUtil::makeFrontTarget();
    struct Case
    {
        sw::float2                  _move;
        sw::AdventureTargetingState _state;
    };
    const Case arrCase[] = {
        { sw::float2{ 0.0f, -0.3f },       sw::AdventureTargetingState::Locked},
        {  sw::float2{ 0.3f, 0.0f },       sw::AdventureTargetingState::Locked},
        {sw::float2{ 0.0f, -0.31f },     sw::AdventureTargetingState::Backflip},
        { sw::float2{ 0.31f, 0.0f }, sw::AdventureTargetingState::SideHopRight},
        {sw::float2{ -0.31f, 0.0f },  sw::AdventureTargetingState::SideHopLeft},
        { sw::float2{ 0.5f, -0.5f },     sw::AdventureTargetingState::Backflip},
        { sw::float2{ 0.6f, -0.5f }, sw::AdventureTargetingState::SideHopRight},
        {  sw::float2{ 0.0f, 1.0f },       sw::AdventureTargetingState::Locked},
        {  sw::float2{ 0.5f, 0.5f },       sw::AdventureTargetingState::Locked},
    };
    for ( const Case& testCase : arrCase )
    {
        sw::AdventureTargeting targeting;
        AdventureTargetingTestUtil::setUp( targeting );
        SW_REQUIRE_TRUE( targeting.press( kEye, kForward, listTarget ) );
        SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, testCase._move, true ) == testCase._state );
    }

    // 뛰지 않으면 옆은 옆걸음이고 뒤는 그대로 선다.
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );
    SW_REQUIRE_TRUE( targeting.press( kEye, kForward, listTarget ) );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sw::float2{ 0.0f, -1.0f } ) == sw::AdventureTargetingState::Locked );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sw::float2{ -1.0f, 0.0f } ) == sw::AdventureTargetingState::StrafeLeft );
}

/**
 * @brief [AdventureTargetingTest] 회피 동안은 입력을 받지 않고 상태가 유지되며, 무적은 먼저 끝나고, 회피가 끝나는 틱에 입력을 다시 받는다
 */
SW_TEST_CASE( AdventureTargetingTest, EvadeLocksInputAndInvulnerabilityEndsFirst )
{
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );
    const sw::vector<sw::LockOnCandidate> listTarget = AdventureTargetingTestUtil::makeFrontTarget();
    SW_REQUIRE_TRUE( targeting.press( kEye, kForward, listTarget ) );

    SW_REQUIRE_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sw::float2{ 0.0f, -1.0f }, true ) == sw::AdventureTargetingState::Backflip );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::isEvading( targeting ) );
    SW_EXPECT_TRUE( targeting.isInvulnerable() );

    const sw::float2 sideInput{ 1.0f, 0.0f };
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sideInput, true ) == sw::AdventureTargetingState::Backflip ); // 0.125
    SW_EXPECT_TRUE( targeting.isInvulnerable() );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sideInput, true ) == sw::AdventureTargetingState::Backflip ); // 0.25 — 무적 끝
    SW_EXPECT_FALSE( targeting.isInvulnerable() );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::isEvading( targeting ) );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sideInput, true ) == sw::AdventureTargetingState::Backflip ); // 0.375

    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sideInput, true ) == sw::AdventureTargetingState::SideHopRight ); // 0.5 — 끝난 틱에 다음 회피
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::isEvading( targeting ) );
    SW_EXPECT_TRUE( targeting.isInvulnerable() );
}

/**
 * @brief [AdventureTargetingTest] 결함: 회피 중 버튼을 떼면 공중에서 끊기고 무적까지 잃었다. 대상은 놓되 회피와 무적은 끝까지 가고 그 뒤 자유가 된다
 */
SW_TEST_CASE( AdventureTargetingTest, ReleaseDoesNotCancelARunningEvade )
{
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );
    const sw::vector<sw::LockOnCandidate> listTarget = AdventureTargetingTestUtil::makeFrontTarget();
    SW_REQUIRE_TRUE( targeting.press( kEye, kForward, listTarget ) );
    SW_REQUIRE_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sw::float2{ 0.0f, -1.0f }, true ) == sw::AdventureTargetingState::Backflip );

    targeting.release();
    SW_EXPECT_FALSE( targeting.isHeld() );
    SW_EXPECT_FALSE( targeting.hasTarget() );
    SW_EXPECT_TRUE( getState( targeting ) == sw::AdventureTargetingState::Backflip );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::isEvading( targeting ) );
    SW_EXPECT_TRUE( targeting.isInvulnerable() );

    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget ) == sw::AdventureTargetingState::Backflip );
    SW_EXPECT_TRUE( targeting.isInvulnerable() );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget ) == sw::AdventureTargetingState::Backflip );
    SW_EXPECT_FALSE( targeting.isInvulnerable() );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget ) == sw::AdventureTargetingState::Backflip );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget ) == sw::AdventureTargetingState::Free );
    SW_EXPECT_FALSE( AdventureTargetingTestUtil::isEvading( targeting ) );
}

/**
 * @brief [AdventureTargetingTest] 옆 뛰기는 대상을 도는 접선 쪽으로 몸을 옮기고, 회피가 아니면 옮기지 않는다
 */
SW_TEST_CASE( AdventureTargetingTest, SideHopMovesTangentToTheTarget )
{
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );
    const sw::vector<sw::LockOnCandidate> listTarget = AdventureTargetingTestUtil::makeFrontTarget();
    SW_REQUIRE_TRUE( targeting.press( kEye, kForward, listTarget ) );
    SW_EXPECT_NEAR( 0.0f, targeting.computeEvadeVelocity( kEye, kForward ).getLength(), 0.001f );

    SW_REQUIRE_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sw::float2{ 1.0f, 0.0f }, true ) == sw::AdventureTargetingState::SideHopRight );
    const sw::float3 velocity = targeting.computeEvadeVelocity( kEye, kForward );
    SW_EXPECT_NEAR( 4.0f, velocity._x, 0.001f );
    SW_EXPECT_NEAR( 0.0f, velocity._z, 0.001f );
}

/**
 * @brief [AdventureTargetingTest] 결함: 회피 중 다시 누르면 상태가 잠금으로 덮였다. 대상은 잡되 상태는 회피 그대로이고, 끝난 틱에 잠금이 된다. 초기화는 회피까지 지운다
 */
SW_TEST_CASE( AdventureTargetingTest, PressDuringEvadeKeepsTheEvadeState )
{
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );
    const sw::vector<sw::LockOnCandidate> listTarget = AdventureTargetingTestUtil::makeFrontTarget();
    SW_REQUIRE_TRUE( targeting.press( kEye, kForward, listTarget ) );
    SW_REQUIRE_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sw::float2{ -1.0f, 0.0f }, true ) == sw::AdventureTargetingState::SideHopLeft );
    targeting.release();

    SW_EXPECT_TRUE( targeting.press( kEye, kForward, listTarget ) );
    SW_EXPECT_TRUE( targeting.hasTarget() );
    SW_EXPECT_TRUE( getState( targeting ) == sw::AdventureTargetingState::SideHopLeft );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget ) == sw::AdventureTargetingState::SideHopLeft );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget ) == sw::AdventureTargetingState::Locked );

    SW_REQUIRE_TRUE( AdventureTargetingTestUtil::update( targeting, listTarget, sw::float2{ 0.0f, -1.0f }, true ) == sw::AdventureTargetingState::Backflip );
    AdventureTargetingTestUtil::setUp( targeting );
    SW_EXPECT_TRUE( getState( targeting ) == sw::AdventureTargetingState::Free );
    SW_EXPECT_FALSE( AdventureTargetingTestUtil::isEvading( targeting ) );
    SW_EXPECT_FALSE( targeting.isInvulnerable() );
}

/**
 * @brief [AdventureTargetingTest] 대상이 사라지거나, 너무 멀어지거나, 오래 가려지면 평행 주목으로 떨어진다. 회피 중에 놓쳐도 회피는 끝까지 간다
 */
SW_TEST_CASE( AdventureTargetingTest, LosingTheTargetFallsBackToParallel )
{
    const sw::vector<sw::LockOnCandidate> listTarget = AdventureTargetingTestUtil::makeFrontTarget();
    const sw::vector<sw::LockOnCandidate> listNone;

    sw::AdventureTargeting gone;
    AdventureTargetingTestUtil::setUp( gone );
    SW_REQUIRE_TRUE( gone.press( kEye, kForward, listTarget ) );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( gone, listNone ) == sw::AdventureTargetingState::Parallel );
    SW_EXPECT_FALSE( gone.hasTarget() );

    sw::vector<sw::LockOnCandidate> listFar = listTarget;
    listFar[0]._position                    = sw::float3{ 0.0f, 0.0f, 32.5f }; // 유지 거리 32 밖
    sw::AdventureTargeting distant;
    AdventureTargetingTestUtil::setUp( distant );
    SW_REQUIRE_TRUE( distant.press( kEye, kForward, listTarget ) );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( distant, listFar ) == sw::AdventureTargetingState::Parallel );

    sw::vector<sw::LockOnCandidate> listHidden = listTarget;
    listHidden[0]._bVisible                    = SW_FALSE;
    sw::AdventureTargeting hidden;
    AdventureTargetingTestUtil::setUp( hidden );
    SW_REQUIRE_TRUE( hidden.press( kEye, kForward, listTarget ) );
    SW_EXPECT_TRUE( hidden.update( kEye, listHidden, sw::float2{}, false, sw::GameSeconds{ 1.0f } ) == sw::AdventureTargetingState::Locked ); // 유예 1 초는 넘지 않았다
    SW_EXPECT_TRUE( hidden.update( kEye, listHidden, sw::float2{}, false, sw::GameSeconds{ 0.125f } ) == sw::AdventureTargetingState::Parallel );

    sw::AdventureTargeting midEvade;
    AdventureTargetingTestUtil::setUp( midEvade );
    SW_REQUIRE_TRUE( midEvade.press( kEye, kForward, listTarget ) );
    SW_REQUIRE_TRUE( AdventureTargetingTestUtil::update( midEvade, listTarget, sw::float2{ 1.0f, 0.0f }, true ) == sw::AdventureTargetingState::SideHopRight );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( midEvade, listNone ) == sw::AdventureTargetingState::SideHopRight );
    SW_EXPECT_FALSE( midEvade.hasTarget() );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::update( midEvade, listNone ) == sw::AdventureTargetingState::Parallel );
}

/**
 * @brief [AdventureTargetingTest] 대상 넘기기는 오른쪽 · 왼쪽으로 옮기고 표적 위치를 갱신하며, 그쪽에 없으면 그대로다. 대상이 움직이면 위치를 따라간다
 */
SW_TEST_CASE( AdventureTargetingTest, CycleAndTrackTheTarget )
{
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );
    sw::vector<sw::LockOnCandidate> listCandidate = AdventureTargetingTestUtil::makeTwoTargets();
    SW_REQUIRE_TRUE( targeting.press( kEye, kForward, listCandidate ) );
    SW_EXPECT_EQUAL( kTargetFront, getTarget( targeting ) );
    SW_EXPECT_NEAR( 10.0f, targeting.getTargetPosition()._z, kHoverTolerance );

    SW_EXPECT_EQUAL( kTargetRight, targeting.cycleTarget( kEye, kForward, listCandidate, 1 ) );
    SW_EXPECT_NEAR( 5.0f, targeting.getTargetPosition()._x, kHoverTolerance );
    SW_EXPECT_EQUAL( kTargetRight, targeting.cycleTarget( kEye, kForward, listCandidate, 1 ) );
    SW_EXPECT_EQUAL( kTargetFront, targeting.cycleTarget( kEye, kForward, listCandidate, -1 ) );

    listCandidate[0]._position = sw::float3{ 2.0f, 0.0f, 12.0f };
    (void)AdventureTargetingTestUtil::update( targeting, listCandidate );
    SW_EXPECT_NEAR( 12.0f, targeting.getTargetPosition()._z, kHoverTolerance );
}

/**
 * @brief [AdventureTargetingTest] 이동 방향: 잡지 않으면 카메라 앞(높이는 뺀다), 잡으면 대상 쪽이 앞이라 옆 입력이 접선이다. 앞이 정해지지 않으면 0 이다
 */
SW_TEST_CASE( AdventureTargetingTest, MoveDirectionFollowsCameraOrTarget )
{
    sw::AdventureTargeting targeting;
    AdventureTargetingTestUtil::setUp( targeting );

    sw::float3 direction = AdventureTargetingTestAccess::computeMoveDirection( targeting, sw::float3{}, sw::float3{ 0.0f, 5.0f, 2.0f }, sw::float2{ 1.0f, 0.0f } );
    SW_EXPECT_NEAR( 1.0f, direction._x, kHoverTolerance );
    SW_EXPECT_NEAR( 0.0f, direction._y, kHoverTolerance );
    SW_EXPECT_NEAR( 0.0f, direction._z, kHoverTolerance );
    direction = AdventureTargetingTestAccess::computeMoveDirection( targeting, sw::float3{}, kForward, sw::float2{ 0.0f, 0.5f } );
    SW_EXPECT_NEAR( 0.5f, direction._z, kHoverTolerance );

    direction = AdventureTargetingTestAccess::computeMoveDirection( targeting, sw::float3{}, sw::float3{ 0.0f, 1.0f, 0.0f }, sw::float2{ 1.0f, 1.0f } ); // 카메라가 바로 위를 본다
    SW_EXPECT_NEAR( 0.0f, direction.getLength(), kHoverTolerance );

    sw::LockOnCandidate east;
    east._id       = kTargetFront;
    east._position = sw::float3{ 10.0f, 3.0f, 0.0f };
    const sw::vector<sw::LockOnCandidate> listEast{ east };
    SW_REQUIRE_TRUE( targeting.press( kEye, sw::float3{ 1.0f, 0.0f, 0.0f }, listEast ) );
    direction = AdventureTargetingTestAccess::computeMoveDirection( targeting, sw::float3{}, kForward, sw::float2{ 1.0f, 0.0f } ); // 앞이 +X 면 오른쪽은 -Z
    SW_EXPECT_NEAR( 0.0f, direction._x, kHoverTolerance );
    SW_EXPECT_NEAR( -1.0f, direction._z, kHoverTolerance );
    direction = AdventureTargetingTestAccess::computeMoveDirection( targeting, sw::float3{}, kForward, sw::float2{ 0.0f, 1.0f } );
    SW_EXPECT_NEAR( 1.0f, direction._x, kHoverTolerance );
    direction = AdventureTargetingTestAccess::computeMoveDirection( targeting, sw::float3{ 10.0f, 0.0f, 0.0f }, kForward, sw::float2{ 1.0f, 0.0f } ); // 대상 위에 섰다
    SW_EXPECT_NEAR( 0.0f, direction.getLength(), kHoverTolerance );
}

/**
 * @brief [AdventureTargetingTest] 회피 중에 쓰고 읽어도 원본과 같이 끝난다
 */
SW_TEST_CASE( AdventureTargetingTest, StateRoundTripResumesTheEvade )
{
    sw::AdventureTargeting original;
    AdventureTargetingTestUtil::setUp( original );
    const sw::vector<sw::LockOnCandidate> listTarget = AdventureTargetingTestUtil::makeFrontTarget();
    SW_REQUIRE_TRUE( original.press( kEye, kForward, listTarget ) );
    SW_REQUIRE_TRUE( AdventureTargetingTestUtil::update( original, listTarget, sw::float2{ 0.0f, -1.0f }, true ) == sw::AdventureTargetingState::Backflip );

    sw::Archive written;
    original.writeState( written );
    sw::AdventureTargeting restored;
    AdventureTargetingTestUtil::setUp( restored );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_EQUAL( kTargetFront, getTarget( restored ) );
    SW_EXPECT_TRUE( restored.isHeld() );
    SW_EXPECT_TRUE( AdventureTargetingTestUtil::isEvading( restored ) );
    SW_EXPECT_NEAR( 10.0f, restored.getTargetPosition()._z, kHoverTolerance );

    for ( int32 tick = 0; tick < 6; ++tick )
    {
        const sw::AdventureTargetingState expected = AdventureTargetingTestUtil::update( original, listTarget );
        const sw::AdventureTargetingState actual   = AdventureTargetingTestUtil::update( restored, listTarget );
        SW_EXPECT_TRUE( expected == actual );
        SW_EXPECT_TRUE( original.isInvulnerable() == restored.isInvulnerable() );
    }
}

/**
 * @brief [AdventureTargetingTest] 결함: NaN 표적 위치를 받아 이동 방향이 NaN 이 됐다. 모르는 상태 · 깨진 표시 · 음수 숨은 시간 · 잘린 바이트와 함께 거절하고 그대로 둔다
 */
SW_TEST_CASE( AdventureTargetingTest, ReadRejectsBrokenBytes )
{
    sw::AdventureTargeting source;
    AdventureTargetingTestUtil::setUp( source );
    sw::Archive written;
    source.writeState( written );
    // 리플렉션 머리 하나 뒤 칸 차례: 표적 선택(안쪽 구조체라 머리 없이 표적 8 · 숨은 시간 4), 표적 위치(12), 회피(4), 무적(4), 상태(열거는 int64, 8), 눌림(1).
    const size_t size       = static_cast<size_t>( written.getSize() );
    const size_t hiddenAt   = sw::StateIO::kReflectedHeaderBytes + sizeof( uint64 );
    const size_t positionAt = hiddenAt + sizeof( float32 );
    const size_t evadeAt    = positionAt + sizeof( sw::float3 );
    const size_t stateAt    = evadeAt + 8;
    const size_t heldAt     = stateAt + sizeof( int64 );
    SW_REQUIRE_EQUAL( heldAt + 1, size );

    sw::AdventureTargeting target;
    AdventureTargetingTestUtil::setUp( target );
    const auto expectRejected = [&]( size_t offset, auto value )
    {
        sw::vector<uint8> listByte( written.getData(), written.getData() + size );
        sw::Memory::copy( listByte.data() + offset, &value, sizeof( value ) );
        sw::Archive reading( listByte.data(), listByte.size() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_TRUE( getState( target ) == sw::AdventureTargetingState::Free );
        SW_EXPECT_FALSE( target.isHeld() );
    };
    const float32 nan = std::numeric_limits<float32>::quiet_NaN();
    expectRejected( hiddenAt, -1.0f );
    expectRejected( positionAt, nan );
    expectRejected( positionAt + 4, std::numeric_limits<float32>::infinity() );
    expectRejected( positionAt + 8, nan );
    expectRejected( evadeAt, nan );
    expectRejected( evadeAt + 4, nan );
    expectRejected( stateAt, static_cast<int64>( 200 ) );
    expectRejected( heldAt, static_cast<uint8>( 2 ) );

    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target.readState( truncated ) );
}

SW_TEST_FILE_END()
