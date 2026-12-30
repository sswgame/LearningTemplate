#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterTraversalDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCharacterTraversal )

namespace
{
    constexpr float32 kStep = 1.0f / 60.0f;

    struct TraversalTestBox
    {
        sw::float3 _min{};
        sw::float3 _max{};
    };

    /** @brief 축 정렬 상자 목록으로 만든 세계입니다. 광선은 slab 검사입니다. */
    class BoxTraversalWorld final : public sw::CharacterTraversalDef::IWorld
    {
    public:
        void add( const sw::float3& min, const sw::float3& max ) { _listBox.push_back( TraversalTestBox{ min, max } ); }

        [[nodiscard]] bool tryRaycast( const sw::float3& origin, const sw::float3& direction, float32 maxDistance, sw::CharacterTraversalDef::IWorld::Hit& outHit ) const override
        {
            bool bHit = false;
            for ( const TraversalTestBox& box : _listBox )
            {
                const float32 arrOrigin[3]    = { origin._x, origin._y, origin._z };
                const float32 arrDirection[3] = { direction._x, direction._y, direction._z };
                const float32 arrMin[3]       = { box._min._x, box._min._y, box._min._z };
                const float32 arrMax[3]       = { box._max._x, box._max._y, box._max._z };
                float32       enter           = 0.0f;
                float32       leave           = maxDistance;
                int32         enterAxis       = -1;
                bool          bMiss           = false;
                for ( int32 axis = 0; axis < 3; ++axis )
                {
                    if ( sw::MathUtil::abs( arrDirection[axis] ) <= sw::MathUtil::kEpsilon )
                    {
                        const bool bOutside = arrOrigin[axis] < arrMin[axis] || arrMax[axis] < arrOrigin[axis];
                        bMiss               = bMiss || bOutside;
                        continue;
                    }
                    const float32 first  = ( arrMin[axis] - arrOrigin[axis] ) / arrDirection[axis];
                    const float32 second = ( arrMax[axis] - arrOrigin[axis] ) / arrDirection[axis];
                    const float32 nearer = sw::MathUtil::min( first, second );
                    if ( nearer > enter )
                    {
                        enter     = nearer;
                        enterAxis = axis;
                    }
                    leave = sw::MathUtil::min( leave, sw::MathUtil::max( first, second ) );
                }
                // 안에서 시작한 광선(enterAxis 없음)은 닿지 않은 것으로 친다
                const bool bNoEntry = bMiss || enterAxis < 0;
                if ( bNoEntry || enter > leave )
                    continue;
                if ( bHit && enter >= outHit._distance )
                    continue;
                float32 arrNormal[3] = { 0.0f, 0.0f, 0.0f };
                arrNormal[enterAxis] = arrDirection[enterAxis] > 0.0f ? -1.0f : 1.0f;
                outHit._distance     = enter;
                outHit._point        = origin + direction * enter;
                outHit._normal       = sw::float3{ arrNormal[0], arrNormal[1], arrNormal[2] };
                bHit                 = true;
            }
            return bHit;
        }

    private:
        sw::vector<TraversalTestBox> _listBox;
    };

/** @brief 컨트롤러 자리를 흉내 냅니다 — 방식이 낸 속도로 몸을 옮깁니다. */
    struct TraversalTestFixture
    {
        sw::CharacterTraversalDef   _tuning;
        sw::CharacterTraversalState _state;
        sw::CharacterTraversalDef::Body _body;
        BoxTraversalWorld           _world;

        sw::CharacterTraversalDef::Output step( const sw::CharacterTraversalDef::Input& input )
        {
            const sw::CharacterTraversalDef::Output output = _tuning.step( _world, input, _body, _state, kStep );
            if ( output._bDrive )
            {
                _body._velocity = output._velocity;
                _body._position += output._velocity * kStep;
            }
            return output;
        }

        void runUntilReleased( const sw::CharacterTraversalDef::Input& input, int32 maxStepCount )
        {
            for ( int32 stepIndex = 0; stepIndex < maxStepCount && _state._mode != sw::TraversalMode::None; ++stepIndex )
            {
                (void)step( input );
            }
        }

        void addFloor() { _world.add( sw::float3{ -50.0f, -1.0f, -50.0f }, sw::float3{ 50.0f, 0.0f, 50.0f } ); }
    };
} // namespace

    /**
 * @brief [CharacterTraversalTest] 장비 버튼은 타지 않을 때만 다음 장비를 고르고 끝에서 처음으로 돌며, 고른 장비의 값이 쓰인다
 */
SW_TEST_CASE( CharacterTraversalTest, GearButtonCyclesWhileNotRiding )
{
    TraversalTestFixture fixture;
    fixture.addFloor();
    fixture._body._bGrounded = true;
    sw::RideGearDef inlineRide;
    inlineRide._footLift = 0.0f;
    fixture._tuning._listRideGear.push_back( inlineRide );

    sw::CharacterTraversalDef::Input pick;
    pick._bGearPressed = true;
    (void)fixture.step( pick );
    SW_EXPECT_EQUAL( 1, fixture._state._gearIndex );

    sw::CharacterTraversalDef::Input mount;
    mount._bRidePressed = true;
    (void)fixture.step( mount );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Ride );
    const sw::TraversalContacts contacts = fixture._tuning.computeContacts( fixture._state, sw::float3{}, 0.0f );
    SW_EXPECT_NEAR( 0.0f, contacts._leftFoot._y, 0.0001f );
    (void)fixture.step( pick );
    SW_EXPECT_EQUAL( 1, fixture._state._gearIndex );

    fixture._state._mode = sw::TraversalMode::None;
    (void)fixture.step( pick );
    SW_EXPECT_EQUAL( 0, fixture._state._gearIndex );
}

// 로프 단추로 머리 위 좁은 레일을 잡아 앞으로 가속해 타고, 점프로 뛰어내린다. 넓은 판은 잡지 않는다.
SW_TEST_CASE( CharacterTraversalTest, SkylineGrabsAnOverheadRailAndRidesIt )
{
    TraversalTestFixture fixture;
    fixture._tuning._bSkyline = true;
    fixture._world.add( sw::float3{ -0.05f, 2.9f, -1.0f }, sw::float3{ 0.05f, 3.1f, 30.0f } );
    fixture._world.add( sw::float3{ 5.0f, 2.9f, -5.0f }, sw::float3{ 15.0f, 3.1f, 5.0f } );
    fixture._body._position = sw::float3{ 10.0f, 0.0f, 0.0f };
    sw::CharacterTraversalDef::Input grab;
    grab._bRopePressed = true;
    (void)fixture.step( grab );
    SW_EXPECT_TRUE( fixture._state._mode != sw::TraversalMode::Skyline );

    fixture._body._position = sw::float3{};
    fixture._state          = sw::CharacterTraversalState{};
    (void)fixture.step( grab );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Skyline );
    sw::CharacterTraversalDef::Input ride;
    ride._localMove = sw::float2{ 0.0f, 1.0f };
    for ( int32 stepIndex = 0; stepIndex < 120; ++stepIndex )
    {
        (void)fixture.step( ride );
    }
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Skyline );
    SW_EXPECT_TRUE( fixture._body._position._z > 5.0f );
    SW_EXPECT_NEAR( 2.9f - fixture._tuning._handHeight, fixture._body._position._y, 0.05f );

    sw::CharacterTraversalDef::Input jump;
    jump._bJumpPressed = true;
    (void)fixture.step( jump );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
    SW_EXPECT_TRUE( fixture._state._velocity._z > 1.0f );
}

// 벽 앞 공중에서 난간을 잡고, 점프로 올라서면 윗면 위에서 끝난다.
SW_TEST_CASE( CharacterTraversalTest, LedgeHangMantlesOntoTheTop )
{
    TraversalTestFixture fixture;
    fixture._tuning._bParkour = true;
    fixture._world.add( sw::float3{ -2.0f, 0.0f, 1.0f }, sw::float3{ 2.0f, 2.0f, 4.0f } );
    fixture._body._position = sw::float3{ 0.0f, 0.2f, 0.55f };
    fixture._body._velocity = sw::float3{ 0.0f, -1.0f, 0.0f };

    (void)fixture.step( sw::CharacterTraversalDef::Input{} );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::LedgeHang );
    SW_EXPECT_NEAR( 2.0f, fixture._state._anchor._y, 0.001f );
    const sw::TraversalContacts contacts = fixture._tuning.computeContacts( fixture._state, fixture._body._position, 0.0f );
    SW_EXPECT_TRUE( contacts._bHands );
    SW_EXPECT_NEAR( 2.0f, contacts._leftHand._y, 0.001f );

    sw::CharacterTraversalDef::Input climb;
    climb._bJumpPressed               = true;
    const sw::CharacterTraversalDef::Output mantleOutput = fixture.step( climb );
    SW_EXPECT_TRUE( mantleOutput._bConsumedJump );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Mantle );
    fixture.runUntilReleased( sw::CharacterTraversalDef::Input{}, 120 );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
    SW_EXPECT_TRUE( fixture._body._position._y > 2.0f );
    SW_EXPECT_TRUE( fixture._body._position._z > 1.0f );
}

// 옆 벽을 달리다 점프하면 벽 바깥 · 위로 튀어 나가고, 잠깐은 다시 잡지 않는다.
SW_TEST_CASE( CharacterTraversalTest, WallRunEndsWithAWallJump )
{
    TraversalTestFixture fixture;
    fixture._tuning._bParkour = true;
    fixture._world.add( sw::float3{ 1.0f, 0.0f, -5.0f }, sw::float3{ 2.0f, 10.0f, 20.0f } );
    fixture._body._position = sw::float3{ 0.45f, 2.0f, 0.0f };
    fixture._body._velocity = sw::float3{ 0.0f, 0.0f, 7.0f };
    sw::CharacterTraversalDef::Input run;
    run._localMove = sw::float2{ 0.0f, 1.0f };

    (void)fixture.step( run );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::WallRun );
    (void)fixture.step( run );
    SW_EXPECT_NEAR( fixture._tuning._wallRunSpeed, fixture._state._velocity._z, 0.001f );

    sw::CharacterTraversalDef::Input jump = run;
    jump._bJumpPressed      = true;
    (void)fixture.step( jump );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
    SW_EXPECT_NEAR( -fixture._tuning._wallJumpSpeed, fixture._state._velocity._x, 0.001f );
    SW_EXPECT_NEAR( fixture._body._jumpSpeed, fixture._state._velocity._y, 0.001f );
    SW_EXPECT_TRUE( fixture._state._releaseLeft > 0.0f );
}

// 슬라이드 중 점프는 마찰로 준 수평 속도에 긴 점프 배율을 곱한다.
SW_TEST_CASE( CharacterTraversalTest, SlideJumpCarriesBoostedSpeed )
{
    TraversalTestFixture fixture;
    fixture._tuning._bParkour = true;
    fixture.addFloor();
    fixture._body._velocity  = sw::float3{ 0.0f, 0.0f, 6.0f };
    fixture._body._bGrounded = true;
    sw::CharacterTraversalDef::Input slide;
    slide._bSlideHeld = true;

    (void)fixture.step( slide );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Slide );
    slide._bJumpPressed = true;
    (void)fixture.step( slide );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
    const float32 slowed = 6.0f - fixture._tuning._slideFriction * kStep;
    SW_EXPECT_NEAR( slowed * fixture._tuning._longJumpBoost, fixture._state._velocity._z, 0.001f );
    SW_EXPECT_NEAR( fixture._body._jumpSpeed, fixture._state._velocity._y, 0.001f );
}

// 모래 비탈에서는 단추 없이 서 있다가 미끄러지고, 다른 재질 비탈에서는 그대로 선다.
SW_TEST_CASE( CharacterTraversalTest, SandSlopeSlidesWithoutTheButton )
{
    class SandSlopeWorld final : public sw::CharacterTraversalDef::IWorld
    {
    public:
        sw::hashed_string _surface{ "sand" };

        [[nodiscard]] bool tryRaycast( const sw::float3& origin, const sw::float3& direction, float32 maxDistance, sw::CharacterTraversalDef::IWorld::Hit& outHit ) const override
        {
            if ( direction._y > -0.5f )
                return false;
            outHit._distance = sw::MathUtil::min( maxDistance, origin._y );
            outHit._point    = sw::float3{ origin._x, 0.0f, origin._z };
            outHit._normal   = sw::float3{ 0.0f, 0.8f, 0.6f };
            outHit._surface  = _surface;
            return true;
        }
    };

    sw::CharacterTraversalDef tuning;
    sw::SurfaceGripDef        sand;
    sand._surface       = sw::hashed_string( "sand" );
    sand._frictionScale = 0.1f;
    tuning._listSlipSurface.push_back( sand );

    SandSlopeWorld    world;
    sw::CharacterTraversalDef::Body body;
    body._bGrounded = true;
    sw::CharacterTraversalState state;
    for ( int32 stepIndex = 0; stepIndex < 30; ++stepIndex )
    {
        const sw::CharacterTraversalDef::Output output = tuning.step( world, sw::CharacterTraversalDef::Input{}, body, state, kStep );
        if ( output._bDrive )
            body._velocity = output._velocity;
    }
    SW_REQUIRE_TRUE( state._mode == sw::TraversalMode::Slide );
    SW_EXPECT_TRUE( state._velocity._z > 1.0f );

    state          = sw::CharacterTraversalState{};
    body._velocity = sw::float3{};
    world._surface = sw::hashed_string( "stone" );
    (void)tuning.step( world, sw::CharacterTraversalDef::Input{}, body, state, kStep );
    SW_EXPECT_TRUE( state._mode == sw::TraversalMode::None );
}

// 낮고 얇은 벽으로 달려가면 넘어서 반대편에 선다.
SW_TEST_CASE( CharacterTraversalTest, VaultClearsALowWall )
{
    TraversalTestFixture fixture;
    fixture._tuning._bParkour = true;
    fixture.addFloor();
    fixture._world.add( sw::float3{ -2.0f, 0.0f, 1.0f }, sw::float3{ 2.0f, 1.0f, 1.2f } );
    fixture._body._position  = sw::float3{ 0.0f, 0.0f, 0.2f };
    fixture._body._velocity  = sw::float3{ 0.0f, 0.0f, 5.0f };
    fixture._body._bGrounded = true;
    sw::CharacterTraversalDef::Input forward;
    forward._localMove = sw::float2{ 0.0f, 1.0f };

    (void)fixture.step( forward );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Vault );
    fixture._body._bGrounded = false;
    fixture.runUntilReleased( forward, 120 );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
    SW_EXPECT_TRUE( fixture._body._position._z > 1.2f );
}

/** @brief [CharacterTraversalTest] `_bAimAlongFacing` 이면 조준 요 대신 몸이 보는 쪽의 머리 위를 겨눈다 */
SW_TEST_CASE( CharacterTraversalTest, RopeAimsAlongFacingWhenAsked )
{
    TraversalTestFixture fixture;
    fixture.addFloor();
    fixture._world.add( sw::float3{ 4.0f, 5.0f, -1.0f }, sw::float3{ 6.0f, 5.3f, 1.0f } ); // +X 쪽 앞 위의 보
    fixture._body._bGrounded = true;
    fixture._body._facingYaw = sw::MathUtil::kHalfPi;
    sw::CharacterTraversalDef::Input rope;
    rope._bRopePressed = true;
    rope._bRopeHeld    = true;

    (void)fixture.step( rope ); // 조준 요 0(+Z)에는 보가 없다
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
    fixture._tuning._bAimAlongFacing = true;
    (void)fixture.step( rope );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Swing );
    SW_EXPECT_TRUE( fixture._state._anchor._x >= 4.0f );
}

/**
 * @brief [CharacterTraversalTest] 당겨 붙기(갈고리)는 고정점으로 곧장 끌려간다. 고정점 바로 위가 설 수 있는 턱이면 그 위로 올라서고(세키로의 갈고리),
 *        턱이 없는 높은 벽이면 절반 속도로 놓는다. `_zipLedgeReach` 가 0 이면 턱이 있어도 놓는다
 */
SW_TEST_CASE( CharacterTraversalTest, ZipPullsToTheAnchorAndPerchesOnALedge )
{
    struct ZipCase
    {
        float32 _wallTop;
        float32 _ledgeReach;
        bool    _bOnTop;
    };
    const ZipCase arrCase[]{ { 6.0f, 1.0f, true }, { 30.0f, 1.0f, false }, { 6.0f, 0.0f, false } };
    for ( const ZipCase& zipCase : arrCase )
    {
        TraversalTestFixture fixture;
        fixture.addFloor();
        fixture._world.add( sw::float3{ -5.0f, 0.0f, 10.0f }, sw::float3{ 5.0f, zipCase._wallTop, 20.0f } ); // 앞(+Z) 10 m 의 건물
        fixture._body._bGrounded       = true;
        fixture._tuning._zipLedgeReach = zipCase._ledgeReach;
        sw::CharacterTraversalDef::Input zip;
        zip._bZipPressed = true;
        zip._pitch       = 0.4f; // 손(1.4 m)에서 벽의 5.6 m 높이를 겨눈다 — 6 m 지붕의 0.4 m 아래

        (void)fixture.step( zip );
        SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Zip );
        SW_EXPECT_NEAR( 10.0f, fixture._state._anchor._z, 0.01f );
        zip._bZipPressed = false;
        for ( int32 stepIndex = 0; stepIndex < 120 && fixture._state._mode == sw::TraversalMode::Zip; ++stepIndex )
        {
            (void)fixture.step( zip );
        }
        SW_EXPECT_TRUE( fixture._body._position._z > 8.5f ); // 고정점 1 m 앞까지 끌려왔다
        if ( zipCase._bOnTop == false )
        {
            SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
            SW_EXPECT_NEAR( fixture._tuning._zipSpeed * 0.5f, fixture._state._velocity.getLength(), 0.5f );
            continue;
        }
        SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Mantle );
        fixture.runUntilReleased( zip, 120 );
        SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
        SW_EXPECT_TRUE( fixture._body._position._y > 5.8f ); // 지붕 위
        SW_EXPECT_TRUE( fixture._body._position._z > 10.0f );
    }
}

// 로프 진자는 길이를 넘지 않고, 놓으면 그때 속도를 그대로 갖고 나간다.
SW_TEST_CASE( CharacterTraversalTest, SwingKeepsRopeLengthAndReleasesWithItsMomentum )
{
    TraversalTestFixture fixture;
    fixture._world.add( sw::float3{ -20.0f, 10.0f, -20.0f }, sw::float3{ 20.0f, 11.0f, 20.0f } );
    fixture._body._position = sw::float3{ 0.0f, 2.0f, 0.0f };
    fixture._body._velocity = sw::float3{ 0.0f, 0.0f, 5.0f };
    sw::CharacterTraversalDef::Input rope;
    rope._bRopePressed = true;
    rope._bRopeHeld    = true;
    rope._pitch        = 1.4f;

    (void)fixture.step( rope );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Swing );
    rope._bRopePressed = false;
    for ( int32 stepIndex = 0; stepIndex < 60; ++stepIndex )
    {
        (void)fixture.step( rope );
    }
    const sw::float3 pivot = fixture._body._position + sw::float3{ 0.0f, fixture._tuning._handHeight, 0.0f };
    SW_EXPECT_TRUE( ( pivot - fixture._state._anchor ).getLength() <= fixture._state._length + 0.01f );

    const sw::float3 releaseVelocity = fixture._state._velocity;
    rope._bRopeHeld                  = false;
    (void)fixture.step( rope );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::None );
    SW_EXPECT_NEAR( releaseVelocity._z, fixture._state._velocity._z, 0.001f );
    SW_EXPECT_NEAR( releaseVelocity._y, fixture._state._velocity._y, 0.001f );
}

// 오르막의 위 성분 속도는 공중이 아니고, 착지는 보드 방향으로 트릭과 넘어짐을 가른다.
SW_TEST_CASE( CharacterTraversalTest, RideTurnsUphillAndJudgesTheLanding )
{
    TraversalTestFixture fixture;
    fixture.addFloor();
    fixture._body._bGrounded = true;
    sw::CharacterTraversalDef::Input mount;
    mount._bRidePressed = true;
    (void)fixture.step( mount );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::Ride );
    const sw::TraversalContacts stance = fixture._tuning.computeContacts( fixture._state, sw::float3{}, 0.0f );
    SW_EXPECT_TRUE( stance._bFeet );
    SW_EXPECT_NEAR( fixture._tuning._rideGear._footLift, stance._leftFoot._y, 0.0001f );

    fixture._state._velocity = sw::float3{ 0.0f, 1.7f, 6.0f };
    sw::CharacterTraversalDef::Input steer;
    steer._localMove                 = sw::float2{ 1.0f, 0.0f };
    const sw::CharacterTraversalDef::Output turned = fixture.step( steer );
    SW_EXPECT_NEAR( 0.0f, fixture._state._trickSpin, 0.0001f );
    SW_EXPECT_NEAR( fixture._tuning._rideGear._turnRate * kStep, turned._facingYaw, 0.001f );

    // 반 바퀴를 돌고 내리면 트릭 하나, 옆으로 내리면 넘어진다.
    fixture._body._position    = sw::float3{};
    fixture._state._velocity   = sw::float3{ 0.0f, -2.0f, 6.0f };
    fixture._state._airTime    = 0.5f;
    fixture._state._trickSpin  = sw::MathUtil::kPi;
    (void)fixture.step( sw::CharacterTraversalDef::Input{} );
    SW_EXPECT_EQUAL( 1, fixture._state._trickCount );
    fixture._state._velocity   = sw::float3{ 0.0f, -2.0f, 6.0f };
    fixture._state._airTime    = 0.5f;
    fixture._state._trickSpin  = sw::MathUtil::kPi * 0.5f;
    (void)fixture.step( sw::CharacterTraversalDef::Input{} );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::Fallen );
}

// 자유 낙하에서 점프로 낙하산을 펴고, 활강은 양력으로 천천히 내려가다 기력이 다하면 끝난다.
SW_TEST_CASE( CharacterTraversalTest, FreeFallOpensTheCanopyAndGlideRunsOutOfStamina )
{
    TraversalTestFixture fixture;
    fixture._tuning._bParachute = true;
    fixture._body._position     = sw::float3{ 0.0f, 500.0f, 0.0f };
    fixture._body._velocity     = sw::float3{ 0.0f, -20.0f, 0.0f };
    (void)fixture.step( sw::CharacterTraversalDef::Input{} );
    SW_REQUIRE_TRUE( fixture._state._mode == sw::TraversalMode::FreeFall );
    sw::CharacterTraversalDef::Input jump;
    jump._bJumpPressed               = true;
    const sw::CharacterTraversalDef::Output opened = fixture.step( jump );
    SW_EXPECT_TRUE( opened._bConsumedJump );
    SW_EXPECT_TRUE( fixture._state._mode == sw::TraversalMode::Parachute );

    TraversalTestFixture glideRig;
    glideRig._tuning._bGlide  = true;
    glideRig._tuning._stamina = 1.0f;
    glideRig._body._position  = sw::float3{ 0.0f, 500.0f, 0.0f };
    glideRig._body._velocity  = sw::float3{ 0.0f, -2.0f, 10.0f };
    (void)glideRig.step( jump );
    SW_REQUIRE_TRUE( glideRig._state._mode == sw::TraversalMode::Glide );
    for ( int32 stepIndex = 0; stepIndex < 30; ++stepIndex )
    {
        (void)glideRig.step( sw::CharacterTraversalDef::Input{} );
    }
    SW_EXPECT_TRUE( glideRig._state._velocity._y > -glideRig._body._gravity * 0.5f );
    glideRig.runUntilReleased( sw::CharacterTraversalDef::Input{}, 60 );
    SW_EXPECT_TRUE( glideRig._state._mode == sw::TraversalMode::None );
}

// 타는 발은 땅 경사를 따라 앞뒤로 벌어지고(오른발이 앞), 인라인 · 빙상 스케이트는 좌우로도 벌어진다.
SW_TEST_CASE( CharacterTraversalTest, RideStanceFollowsTheSlopeAndSpreadsSideways )
{
    TraversalTestFixture fixture;
    fixture._tuning._rideGear._stanceWidth = 0.1f;
    fixture._state._mode                   = sw::TraversalMode::Ride;
    fixture._state._normal                 = sw::float3{ 0.0f, 0.8f, -0.6f }; // +Z 로 오르는 비탈
    const sw::TraversalContacts contacts = fixture._tuning.computeContacts( fixture._state, sw::float3{}, 0.0f );
    SW_EXPECT_TRUE( contacts._bFeet );
    SW_EXPECT_TRUE( contacts._rightFoot._y > contacts._leftFoot._y );
    SW_EXPECT_NEAR( 0.2f, contacts._rightFoot._x - contacts._leftFoot._x, 0.001f );
}

// 고정한 점에 기대는 방식(로프 · 벽 · 난간 · 레일)만 "기댄다" 로 답하고, 그렇지 않은 방식은 손 · 발 접점도 없다(`TraversalMode` 의 `ENUMERATOR( Data )`).
SW_TEST_CASE( CharacterTraversalTest, HoldingFollowsTheModeList )
{
    TraversalTestFixture fixture;
    for ( const sw::TraversalMode holding : { sw::TraversalMode::ZoneClimb, sw::TraversalMode::Swing, sw::TraversalMode::Zip, sw::TraversalMode::WallRun, sw::TraversalMode::WallClimb,
                                              sw::TraversalMode::LedgeHang, sw::TraversalMode::Mantle, sw::TraversalMode::Vault, sw::TraversalMode::Skyline } )
    {
        fixture._state.enter( holding );
        SW_EXPECT_TRUE( fixture._state.isHolding() );
    }
    for ( const sw::TraversalMode loose : { sw::TraversalMode::None, sw::TraversalMode::FreeFall, sw::TraversalMode::Parachute, sw::TraversalMode::Glide, sw::TraversalMode::Slide,
                                           sw::TraversalMode::Ride, sw::TraversalMode::Grind, sw::TraversalMode::Fallen } )
    {
        fixture._state.enter( loose );
        SW_EXPECT_FALSE( fixture._state.isHolding() );
    }
    for ( const sw::TraversalMode bare : { sw::TraversalMode::None, sw::TraversalMode::ZoneClimb, sw::TraversalMode::FreeFall, sw::TraversalMode::Vault, sw::TraversalMode::Slide,
                                           sw::TraversalMode::Fallen } )
    {
        fixture._state.enter( bare );
        const sw::TraversalContacts contacts = fixture._tuning.computeContacts( fixture._state, sw::float3{}, 0.0f );
        SW_EXPECT_FALSE( contacts._bHands );
        SW_EXPECT_FALSE( contacts._bFeet );
    }
}

SW_TEST_FILE_END()
