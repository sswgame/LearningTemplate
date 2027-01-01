// 스포츠 공의 물리 — 진공 포물선 · 회전 휨 · 튕김 높이 · 구름 정지 · 관통 없음 · 예측 · 겨눈 발사 · 구멍 통과 · 상태 왕복
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallShapeWorld.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestBallDef )

using namespace sw;

namespace
{
    constexpr StepSeconds kBallStep{ constant::time::kDefaultFixedStepSeconds };
    constexpr int32       kStepsPerSecond = 60;
    constexpr int32       kMaxSettleStep  = kStepsPerSecond * 60; ///< 구르거나 튀다 멈출 때까지 기다리는 가장 긴 걸음

    /** @brief 저항과 회전 힘이 없는 공과 평평한 땅입니다. */
    struct BallDefTest
    {
        BallDef        _ball{};
        BallSurfaceDef _surface{};
        BallShapeWorld _sky{}; ///< 도형이 없는 경기장
        BallShapeWorld _ground{};

        BallDefTest()
        {
            _ball._radius         = 0.12f;
            _ball._gravity        = 9.81f;
            _ball._bounceSpeed    = 0.4f;
            _ball._restSpeed      = 0.15f;
            _surface._restitution = 0.76f;
            _surface._friction    = 0.6f;
            _surface._rollingDrag = 0.3f;
            _ground.addPlane( float3{}, float3::Up, _surface );
        }

        static BallState launch( const float3& position, const float3& velocity, const float3& spin = float3{} )
        {
            BallState state;
            state._position = position;
            state._velocity = velocity;
            state._spin     = spin;
            state._phase    = BallPhase::Flight;
            return state;
        }

        void advance( BallState& inoutState, const IBallWorld& world, int32 stepCount ) const
        {
            for ( int32 index = 0; index < stepCount; ++index )
            {
                (void)_ball.step( inoutState, world, kBallStep );
            }
        }
    };
} // namespace

/** @brief [BallDefTest] 저항이 없으면 1 초 뒤의 자리가 포물선 식과 같다 */
SW_TEST_CASE_F( BallDefTest, FliesTheVacuumParabola )
{
    BallState ball = launch( float3{ 0.0f, 1.0f, 0.0f }, float3{ 3.0f, 8.0f, 0.0f } );
    advance( ball, _sky, kStepsPerSecond );
    SW_EXPECT_NEAR( 3.0f, ball._position._x, 1.0e-3f );
    SW_EXPECT_NEAR( 1.0f + 8.0f - 0.5f * _ball._gravity, ball._position._y, 1.0e-3f );
    SW_EXPECT_NEAR( 0.0f, ball._position._z, 1.0e-6f );
}

/** @brief [BallDefTest] 옆으로 도는 공은 회전 × 속도 쪽으로 휘고, 거꾸로 돌리면 거울처럼 휜다 */
SW_TEST_CASE_F( BallDefTest, SpinCurvesTheFlight )
{
    _ball._spinLift  = 0.01f;
    const float3 to  = float3{ 20.0f, 5.0f, 0.0f };
    BallState    ccw = launch( float3::Up, to, float3::Up * 10.0f );
    BallState    cw  = launch( float3::Up, to, float3::Up * -10.0f );
    advance( ccw, _sky, kStepsPerSecond );
    advance( cw, _sky, kStepsPerSecond );
    SW_EXPECT_TRUE( ccw._position._z < -0.5f );
    SW_EXPECT_NEAR( ccw._position._z, -cw._position._z, 1.0e-3f );
}

/** @brief [BallDefTest] 떨어뜨린 공은 반발 계수의 제곱만큼 다시 오른다 */
SW_TEST_CASE_F( BallDefTest, BouncesToTheRestitutionHeight )
{
    constexpr float32 kDrop = 2.0f;
    BallState         ball  = launch( float3::Up * ( kDrop + _ball._radius ), float3{} );
    int32             step  = 0;
    while ( _ball.step( ball, _ground, kBallStep ) == false && step < kMaxSettleStep )
    {
        ++step;
    }
    float32 top = 0.0f;
    for ( int32 index = 0; index < kStepsPerSecond; ++index )
    {
        (void)_ball.step( ball, _ground, kBallStep );
        top = MathUtil::max( top, ball._position._y - _ball._radius );
    }
    SW_EXPECT_NEAR( kDrop * _surface._restitution * _surface._restitution, top, 0.03f );
}

/** @brief [BallDefTest] 구르는 공은 감속만큼 가서 멈추고, 멈춘 공은 움직이지 않는다 */
SW_TEST_CASE_F( BallDefTest, RollsToRest )
{
    constexpr float32 kSpeed = 3.0f;
    BallState         ball   = launch( float3::Up * _ball._radius, float3::UnitX * kSpeed );
    ball._phase              = BallPhase::Rolling;
    for ( int32 step = 0; step < kMaxSettleStep && ball._phase != BallPhase::Rest; ++step )
    {
        (void)_ball.step( ball, _ground, kBallStep );
    }
    SW_REQUIRE_TRUE( ball._phase == BallPhase::Rest );
    const float32 expected = ( kSpeed * kSpeed - _ball._restSpeed * _ball._restSpeed ) / ( 2.0f * _surface._rollingDrag );
    SW_EXPECT_NEAR( expected, ball._position._x, 0.1f );
    const float3 rested = ball._position;
    advance( ball, _ground, kStepsPerSecond );
    SW_EXPECT_TRUE( ball._position == rested );
}

/** @brief [BallDefTest] 튀던 공은 땅 위에서 멈춘다 */
SW_TEST_CASE_F( BallDefTest, BouncingSettlesOnTheGround )
{
    BallState ball = launch( float3::Up * 2.0f, float3{ 2.0f, 3.0f, 1.0f } );
    advance( ball, _ground, kMaxSettleStep );
    SW_EXPECT_TRUE( ball._phase == BallPhase::Rest );
    SW_EXPECT_NEAR( _ball._radius, ball._position._y, 0.01f );
}

/** @brief [BallDefTest] 한 걸음에 벽 두께의 수십 배를 가는 공도 벽을 뚫지 않는다 */
SW_TEST_CASE_F( BallDefTest, FastBallDoesNotTunnel )
{
    constexpr float32 kWallX = 5.0f;
    BallShapeWorld    wall;
    wall.addBox( float3{ kWallX, -20.0f, -20.0f }, float3{ kWallX + 0.05f, 20.0f, 20.0f }, _surface );
    BallState ball      = launch( float3{}, float3::UnitX * 80.0f );
    float32   farthestX = 0.0f;
    for ( int32 step = 0; step < kStepsPerSecond; ++step )
    {
        (void)_ball.step( ball, wall, kBallStep );
        farthestX = MathUtil::max( farthestX, ball._position._x );
    }
    SW_EXPECT_TRUE( farthestX < kWallX );
    SW_EXPECT_TRUE( ball._velocity._x < 0.0f );
}

/** @brief [BallDefTest] 앞서 센 자리는 실제로 걸은 자리와 같다 */
SW_TEST_CASE_F( BallDefTest, PredictionMatchesTheRealSteps )
{
    _ball._drag     = 0.0227f;
    _ball._spinLift = 0.0044f;
    BallState      ball = launch( float3::Up * 2.0f, float3{ 4.0f, 5.0f, 1.0f }, float3::UnitZ * 12.0f );
    vector<float3> listPath;
    _ball.predict( ball, _ground, kBallStep, Duration::fromSeconds( 2 ), listPath );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kStepsPerSecond * 2 ), listPath.size() );
    bool bSame = true;
    for ( const float3& expected : listPath )
    {
        (void)_ball.step( ball, _ground, kBallStep );
        bSame = bSame && ball._position == expected;
    }
    SW_EXPECT_TRUE( bSame );
}

/** @brief [BallDefTest] 겨눈 발사는 저항과 회전이 있어도 목표를 지나고, 위에서 들어온 공만 구멍을 지난 것으로 본다 */
SW_TEST_CASE_F( BallDefTest, AimedLaunchPassesTheOpening )
{
    _ball._drag     = 0.0227f;
    _ball._spinLift = 0.0044f;
    BallOpening rim;
    rim._center     = float3{ 0.0f, 3.05f, 7.0f };
    rim._direction  = float3::Down;
    rim._halfWidth  = float3::UnitX * 0.05f; // 목표에서 5 cm 안이다
    rim._halfHeight = float3::UnitZ * 0.05f;
    rim._bRound     = SW_TRUE;

    BallLaunchDesc desc;
    desc._from          = float3::Up * 2.35f;
    desc._to            = rim._center;
    desc._spin          = float3::UnitX * -12.0f;
    desc._apexClearance = 1.4f;
    BallState ball      = launch( desc._from, _ball.computeLaunchVelocity( desc, kBallStep ), desc._spin );
    int32     passCount = 0;
    for ( int32 step = 0; step < kStepsPerSecond * 2; ++step )
    {
        const float3 previous = ball._position;
        (void)_ball.step( ball, _sky, kBallStep );
        passCount += rim.isCrossedBy( previous, ball._position ) ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 1, passCount );
    SW_EXPECT_FALSE( rim.isCrossedBy( rim._center + float3::Down, rim._center + float3::Up ) ); // 밑에서 올라온 공이다
}

/** @brief [BallDefTest] 시간을 정해 겨눈 공은 저항과 옆 회전이 있어도 그 시간 뒤에 목표에 있고, 가운데 길은 회전이 미는 쪽의 반대로 돈다 */
SW_TEST_CASE_F( BallDefTest, TimedLaunchArrivesOnTime )
{
    constexpr int32 kFlightStep = 36;
    _ball._drag                 = 0.0116f;
    _ball._spinLift             = 0.004f;
    const float3 from           = float3::Up * _ball._radius;
    const float3 to             = float3{ 1.0f, 1.2f, 10.0f };
    const float3 spin           = float3::Up * -45.0f;
    BallState    ball           = launch( from, _ball.computeTimedVelocity( from, to, spin, Duration::fromSeconds( kFlightStep * kBallStep.count() ), kBallStep ), spin );
    advance( ball, _sky, kFlightStep / 2 );
    const float32 straightX = MathUtil::lerp( from._x, to._x, ( ball._position._z - from._z ) / ( to._z - from._z ) );
    SW_EXPECT_TRUE( ball._position._x > straightX + 0.1f );
    advance( ball, _sky, kFlightStep / 2 );
    SW_EXPECT_TRUE( float3::isWithinDistance( ball._position, to, 0.02f ) );
}

/** @brief [BallDefTest] 네모 구멍은 모서리까지, 둥근 구멍은 타원 안만 지난 것으로 본다 */
SW_TEST_CASE_F( BallDefTest, OpeningShapeDecidesTheCorner )
{
    BallOpening goal;
    goal._direction     = float3::UnitX;
    goal._halfWidth     = float3::UnitZ * 3.0f;
    goal._halfHeight    = float3::UnitY * 1.0f;
    const float3 corner = float3{ 0.0f, 0.9f, 2.7f };
    SW_EXPECT_TRUE( goal.isCrossedBy( corner - float3::UnitX, corner + float3::UnitX ) );
    goal._bRound = SW_TRUE;
    SW_EXPECT_FALSE( goal.isCrossedBy( corner - float3::UnitX, corner + float3::UnitX ) );
}

/** @brief [BallDefTest] 나는 공의 상태를 쓰고 읽으면 남은 걸음이 비트까지 같다 */
SW_TEST_CASE_F( BallDefTest, StateRoundTripsMidFlight )
{
    BallState ball = launch( float3::Up * 2.0f, float3{ 4.0f, 5.0f, 1.0f }, float3::UnitZ * 12.0f );
    advance( ball, _ground, kStepsPerSecond / 2 );
    const TypeInfo& type = *BallState::StaticType();
    vector<uint8>   bytes;
    BallState       restored;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &ball, type, bytes ) );
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &restored, type, bytes.data(), bytes.size() ).isRead() );
    advance( ball, _ground, kStepsPerSecond );
    advance( restored, _ground, kStepsPerSecond );
    bytes.clear();
    vector<uint8> restoredBytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &ball, type, bytes ) );
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &restored, type, restoredBytes ) );
    SW_EXPECT_TRUE( bytes == restoredBytes );
}

SW_TEST_FILE_END()
