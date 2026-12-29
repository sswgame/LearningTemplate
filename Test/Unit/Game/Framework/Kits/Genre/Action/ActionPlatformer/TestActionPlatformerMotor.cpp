#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerMotor.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestActionPlatformerMotor )
using namespace sw;

namespace
{
    /** @struct ActionTerrainGridTestAccess @brief `ActionTerrainGrid` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ActionTerrainGridTestAccess
    {
        static constexpr const utf8* kIsDirt = "isDirt";

        static bool isDirt( const ActionTerrainGrid& self, int32 x, int32 y ) { return test::ReflectedMethod<bool( int32, int32 )>::call( self, kIsDirt, x, y ); }
    };
} // namespace

// ActionPlatformerBodyTest — 이동 모드: 격자 읽기(흙 · 갈고리 지점), 갈고리 거리 경계와 늘어나지 않는 줄, 활공 낙하 상한과 설정 되돌림, 드릴 진입 · 튀어나옴 · 그만둠 · 바위, 상태 왕복.
// 결함: 흙에 닿기 전에 바위에 막히면 찾기 시간이 멈춰 드릴 모드에 갇혔다 · 수치가 깨진 상태를 받았다. 키트 Game_ActionPlatformer(nogpu).

namespace
{
    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kEventsField = "_events";

    /** @brief 몸 테스트의 규칙 자산이다 — 움직임 규칙은 데이터에만 있고 몸 설정은 `ActionMotorDef` 초기값을 쓴다. */
    constexpr const utf8* kBodyCatalogXML = R"(<ActionPlatformer>
  <Motor halfExtents="0.35,0.45" runSpeed="7" groundAcceleration="70" airAcceleration="40" jumpHeight="3.2" timeToApex="0.38" fallGravityScale="1.6" jumpCutRatio="0.45" maxFallSpeed="18" coyoteTime="0.1" jumpBufferTime="0.12" wallSlideSpeed="2.5" wallJumpSpeedX="7.5" wallJumpSpeedY="12" wallJumpLockTime="0.15" dashSpeed="18" dashDuration="0.15" dashCooldown="0.3" climbSpeed="4" dropThroughTime="0.25" dashEndSpeedScale="0.4" climbJumpScale="0.8" climbSideScale="0.5" moveDeadzone="0.1" extraJumpCount="0" airDashCount="1" wallJump="true"/>
  <Grading><Grade id="S" min="90"/></Grading>
</ActionPlatformer>)";

    constexpr float32 kBodyStep      = 1.0f / 60.0f;
    constexpr float32 kBodyTolerance = sw::MathUtil::kCoarseEpsilon;

    // 갈고리 지점은 (6.5, 9.5)다.
    constexpr const utf8* kOpenRoom = R"(
############
#          #
#     O    #
#          #
#          #
#          #
#          #
#          #
#          #
#          #
#          #
############
)";

    // 흙은 x 5..7, y 1..3 이다.
    constexpr const utf8* kDirtRoom = R"(
############
#          #
#          #
#    DDD   #
#    DDD   #
#    DDD   #
############
)";

    // 흙(y 2, x 5..7) 바로 오른쪽이 바위다.
    constexpr const utf8* kDirtThenRockRoom = R"(
############
#          #
#    DDD#  #
#          #
############
)";

    // 칸 0.5: 바위(x 4)가 흙(x 5) 앞을 막는다. 몸에서 앞으로 0.65 를 보면 바위 너머의 흙이 보인다.
    constexpr const utf8* kRockBeforeDirtRoom = R"(
#########
#       #
#   #D  #
#       #
#########
)";

    struct ActionPlatformerBodyTestUtil
    {
        /** @brief 갈고리 줄 길이입니다(`_ropeLength` 는 `PROPERTY( RuntimeState )` 칸). */
        static float32 getRopeLength( const sw::ActionPlatformerMotor& body ) { return sw::test::ReflectedFieldRead::read<float32>( body, "_ropeLength" ); }

        /** @brief 이번 틱에 @p event 비트가 났는지 봅니다(`_events` 는 `PROPERTY( NoSave )` 칸). */
        static bool hasEvent( const sw::ActionPlatformerMotor& body, sw::ActionMotorEvent event ) { return sw::EnumUtil::hasAnyFlag( sw::test::ReflectedFieldRead::read<sw::ActionMotorEvent>( body, kEventsField ), event ); }
        /** @brief 갈고리 걸린 자리입니다(`_anchor` 는 `PROPERTY( RuntimeState )` 칸). */
        static const sw::float2& getAnchor( const sw::ActionPlatformerMotor& body ) { return sw::test::ReflectedFieldRead::readReference<sw::float2>( body, "_anchor" ); }
        /** @brief 기반 몸입니다(`_motor` 는 `PROPERTY( RuntimeState )` 칸). */
        static const sw::PlatformerMotor2D& getMotor( const sw::ActionPlatformerMotor& body ) { return sw::test::ReflectedFieldRead::readReference<sw::PlatformerMotor2D>( body, "_motor" ); }
        /** @brief 격자 칸 수입니다(`_topology` 는 `PROPERTY( NoSave )` 칸). */
        static const sw::GridTopology& getTopology( const sw::ActionTerrainGrid& grid ) { return sw::test::ReflectedFieldRead::readReference<sw::GridTopology>( grid, "_topology" ); }

        /** @brief 갈고리 지점을 더합니다(운영은 칠한 글에서 채운다. `_listGrapplePoint` 는 `PROPERTY( NoSave )` 칸). */
        static void addGrapplePoint( sw::ActionTerrainGrid& grid, const sw::float2& point ) { sw::test::ReflectedFieldRead::edit<sw::vector<sw::float2>>( grid, "_listGrapplePoint" ).push_back( point ); }

        static sw::ActionMotorInput makeDrillInput( float32 moveX, float32 moveY )
        {
            sw::ActionMotorInput input;
            input._motor._move = sw::float2{ moveX, moveY };
            input._bDrillHeld  = SW_TRUE;
            return input;
        }

        static sw::ActionMotorInput makeGrappleInput( bool bPressed, bool bHeld )
        {
            sw::ActionMotorInput input;
            input._bGrapplePressed = bPressed ? SW_TRUE : SW_FALSE;
            input._bGrappleHeld    = bHeld ? SW_TRUE : SW_FALSE;
            return input;
        }

        static sw::ActionMotorInput makeGlideInput()
        {
            sw::ActionMotorInput input;
            input._bGlideHeld = SW_TRUE;
            return input;
        }

        /** @brief @p event 가 날 때까지(또는 @p maxTicks 까지) 돌리고 났으면 true 입니다. */
        static bool runUntilEvent( sw::ActionPlatformerMotor& body, const sw::PlatformTileMap& map, const sw::ActionTerrainGrid& terrain, const sw::ActionMotorInput& input, sw::ActionMotorEvent event, int32 maxTicks )
        {
            for ( int32 tick = 0; tick < maxTicks; ++tick )
            {
                body.update( map, terrain, input, sw::GameSeconds{ kBodyStep } );
                if ( ActionPlatformerBodyTestUtil::hasEvent( body, event ) )
                    return true;
            }
            return false;
        }
    };
} // namespace

/**
 * @brief [ActionTerrainGridTest] 글은 첫 줄이 맨 위이고, 'D' 는 기반 지형의 벽이 되며, 'O' 는 칸 가운데 갈고리 지점이다(칸 크기 · 원점 반영). 격자 밖은 흙이 아니다
 */
SW_TEST_CASE( ActionTerrainGridTest, LoadsDirtAndGrapplePointsFromText )
{
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid grid;
    SW_REQUIRE_TRUE( grid.loadFromDetachedText( "D O\r\n\n  #\n", 2.0f, sw::float2{ 10.0f, 20.0f }, map ) );
    SW_EXPECT_EQUAL( 3, ActionPlatformerBodyTestUtil::getTopology( grid )._width );
    SW_EXPECT_EQUAL( 2, ActionPlatformerBodyTestUtil::getTopology( grid )._height );

    SW_EXPECT_TRUE( ActionTerrainGridTestAccess::isDirt( grid, 0, 1 ) );
    SW_EXPECT_FALSE( ActionTerrainGridTestAccess::isDirt( grid, 0, 0 ) );
    SW_EXPECT_FALSE( ActionTerrainGridTestAccess::isDirt( grid, -1, 1 ) );
    SW_EXPECT_FALSE( ActionTerrainGridTestAccess::isDirt( grid, 3, 1 ) );
    SW_EXPECT_FALSE( ActionTerrainGridTestAccess::isDirt( grid, 0, 2 ) );
    SW_EXPECT_TRUE( grid.isDirtAt( sw::float2{ 11.0f, 23.0f } ) );
    SW_EXPECT_FALSE( grid.isDirtAt( sw::float2{ 9.9f, 23.0f } ) ); // 원점 왼쪽
    SW_EXPECT_FALSE( grid.isDirtAt( sw::float2{ 11.0f, 21.0f } ) );

    SW_EXPECT_TRUE( map.getTile( 0, 1 ) == sw::PlatformTile::Solid );
    SW_EXPECT_TRUE( map.getTile( 2, 1 ) == sw::PlatformTile::Empty );
    SW_EXPECT_TRUE( map.getTile( 2, 0 ) == sw::PlatformTile::Solid );

    SW_REQUIRE_EQUAL( size_t( 1 ), grid.getGrapplePoints().size() );
    SW_EXPECT_NEAR( 15.0f, grid.getGrapplePoints()[0]._x, kBodyTolerance );
    SW_EXPECT_NEAR( 23.0f, grid.getGrapplePoints()[0]._y, kBodyTolerance );

    SW_REQUIRE_TRUE( grid.loadFromDetachedText( "   \n", 1.0f, sw::float2{}, map ) ); // 다시 읽으면 앞 내용이 남지 않는다
    SW_EXPECT_TRUE( grid.getGrapplePoints().empty() );
    SW_EXPECT_FALSE( ActionTerrainGridTestAccess::isDirt( grid, 0, 0 ) );
}

/**
 * @brief [ActionTerrainGridTest] 칸 크기가 0 이하면 읽기를 거절하고 격자를 그대로 둔다
 */
SW_TEST_CASE( ActionTerrainGridTest, RejectsNonPositiveTileSize )
{
    SW_EXPECT_LOG( "PlatformerMotor2D.PlatformTileMapRefusedXTiles" );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid grid;
    SW_REQUIRE_TRUE( grid.loadFromDetachedText( "D\n", 1.0f, sw::float2{}, map ) );
    SW_EXPECT_FALSE( grid.loadFromDetachedText( "  \n", 0.0f, sw::float2{}, map ) );
    SW_EXPECT_FALSE( grid.loadFromDetachedText( "  \n", -1.0f, sw::float2{}, map ) );
    SW_EXPECT_TRUE( ActionTerrainGridTestAccess::isDirt( grid, 0, 0 ) );
}

/**
 * @brief [ActionTerrainGridTest] 갈고리 찾기는 거리 양 끝을 포함해 가장 가까운 것을 고르고, 같으면 앞 번호이며, 범위 안에 없으면 −1 이다
 */
SW_TEST_CASE( ActionTerrainGridTest, FindGrapplePointHonorsRangeBoundsAndTies )
{
    sw::ActionTerrainGrid grid;
    SW_EXPECT_FALSE( grid.findGrapplePoint( sw::float2{}, 0.0f, 100.0f ).has_value() );
    ActionPlatformerBodyTestUtil::addGrapplePoint( grid, sw::float2{ 0.5f, 0.0f } );
    ActionPlatformerBodyTestUtil::addGrapplePoint( grid, sw::float2{ 3.0f, 0.0f } );
    ActionPlatformerBodyTestUtil::addGrapplePoint( grid, sw::float2{ -3.0f, 0.0f } );

    SW_EXPECT_TRUE( grid.findGrapplePoint( sw::float2{}, 0.5f, 5.0f ) == 0 ); // 최소 거리 포함
    SW_EXPECT_TRUE( grid.findGrapplePoint( sw::float2{}, 1.0f, 3.0f ) == 1 ); // 최대 거리 포함, 동률은 앞 번호
    SW_EXPECT_FALSE( grid.findGrapplePoint( sw::float2{}, 1.0f, 2.99f ).has_value() );
    SW_EXPECT_FALSE( grid.findGrapplePoint( sw::float2{}, 3.01f, 100.0f ).has_value() );
}

/**
 * @brief [ActionPlatformerBodyTest] 활공은 공중에서만 켜져 낙하 속도를 상한 아래로 묶고, 떼면 원래 설정으로 돌아간다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, GlideLimitsFallSpeedAndRestoresSettings )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kOpenRoom, 1.0f, sw::float2{}, map ) );
    const sw::PlatformerSettings& motorSettings = catalog.getMotorSettings();
    const sw::ActionMotorDef&      bodySettings  = catalog.getActionMotorSettings();

    sw::ActionPlatformerMotor gliding;
    gliding.initialize( catalog );
    gliding.setPosition( sw::float2{ 3.5f, 9.5f } );
    sw::ActionPlatformerMotor falling;
    falling.initialize( catalog );
    falling.setPosition( sw::float2{ 3.5f, 9.5f } );

    const sw::ActionMotorInput glideInput = ActionPlatformerBodyTestUtil::makeGlideInput();
    gliding.update( map, terrain, glideInput, sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( gliding.getMode() == sw::ActionMoveMode::Glide );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( gliding, sw::ActionMotorEvent::GlideStarted ) );
    SW_EXPECT_NEAR( bodySettings._glideFallSpeed, ActionPlatformerBodyTestUtil::getMotor( gliding ).getSettings()._maxFallSpeed, kBodyTolerance );

    for ( int32 tick = 0; tick < 30; ++tick )
    {
        gliding.update( map, terrain, glideInput, sw::GameSeconds{ kBodyStep } );
        falling.update( map, terrain, sw::ActionMotorInput{}, sw::GameSeconds{ kBodyStep } );
        SW_EXPECT_TRUE( gliding.getVelocity()._y >= -bodySettings._glideFallSpeed - kBodyTolerance );
        SW_EXPECT_FALSE( ActionPlatformerBodyTestUtil::hasEvent( gliding, sw::ActionMotorEvent::GlideStarted ) ); // 켤 때 한 번만 알린다
    }
    SW_EXPECT_TRUE( falling.getVelocity()._y < -bodySettings._glideFallSpeed ); // 활공 없이는 상한을 넘는다

    gliding.update( map, terrain, sw::ActionMotorInput{}, sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( gliding.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( gliding, sw::ActionMotorEvent::GlideEnded ) );
    SW_EXPECT_NEAR( motorSettings._maxFallSpeed, ActionPlatformerBodyTestUtil::getMotor( gliding ).getSettings()._maxFallSpeed, kBodyTolerance );
    SW_EXPECT_NEAR( motorSettings._fallGravityScale, ActionPlatformerBodyTestUtil::getMotor( gliding ).getSettings()._fallGravityScale, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 땅에 닿으면 활공이 스스로 끝나고, 서 있는 동안에는 눌러도 켜지지 않는다. 위치를 옮겨도 활공이 풀린다. 0 시간 틱은 사건만 지운다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, GlideEndsOnGround )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kOpenRoom, 1.0f, sw::float2{}, map ) );
    const sw::PlatformerSettings& motorSettings = catalog.getMotorSettings();
    sw::ActionPlatformerMotor      body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 3.5f, 1.8f } );

    const sw::ActionMotorInput glideInput = ActionPlatformerBodyTestUtil::makeGlideInput();
    SW_REQUIRE_TRUE( ActionPlatformerBodyTestUtil::runUntilEvent( body, map, terrain, glideInput, sw::ActionMotorEvent::GlideEnded, 120 ) );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::getMotor( body ).isGrounded() );

    body.update( map, terrain, glideInput, sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_FALSE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::GlideStarted ) );

    body.setPosition( sw::float2{ 3.5f, 9.5f } );
    body.update( map, terrain, sw::ActionMotorInput{}, sw::GameSeconds{ kBodyStep } );
    body.update( map, terrain, glideInput, sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( body.getMode() == sw::ActionMoveMode::Glide );
    const sw::float2 before = body.getPosition();
    body.update( map, terrain, glideInput, sw::GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 0u, sw::test::ReflectedFieldRead::read<uint32>( body, kEventsField ) );
    SW_EXPECT_NEAR( before._y, body.getPosition()._y, kBodyTolerance );
    body.setPosition( sw::float2{ 4.5f, 9.5f } );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_NEAR( motorSettings._maxFallSpeed, ActionPlatformerBodyTestUtil::getMotor( body ).getSettings()._maxFallSpeed, kBodyTolerance );
    SW_EXPECT_NEAR( 0.0f, body.getVelocity()._y, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 갈고리는 거리 범위 안의 지점에만 걸리고, 매달린 동안 줄이 늘어나지 않으며, 놓으면 진자 속도를 그대로 기반 몸에 넘긴다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, GrappleKeepsRopeLengthAndHandsVelocityBack )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kOpenRoom, 1.0f, sw::float2{}, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );

    // 지점 바로 옆(최소 거리 0.75 안)에서는 걸리지 않는다.
    body.setPosition( sw::float2{ 6.5f, 9.0f } );
    body.update( map, terrain, ActionPlatformerBodyTestUtil::makeGrappleInput( true, true ), sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_FALSE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::GrappleAttached ) );

    body.setPosition( sw::float2{ 3.5f, 6.5f } );
    body.update( map, terrain, ActionPlatformerBodyTestUtil::makeGrappleInput( true, true ), sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( body.getMode() == sw::ActionMoveMode::Grapple );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::GrappleAttached ) );
    SW_EXPECT_NEAR( 6.5f, ActionPlatformerBodyTestUtil::getAnchor( body )._x, kBodyTolerance );
    SW_EXPECT_NEAR( 9.5f, ActionPlatformerBodyTestUtil::getAnchor( body )._y, kBodyTolerance );
    const float32 rope = ActionPlatformerBodyTestUtil::getRopeLength( body );
    SW_EXPECT_NEAR( 4.2426f, rope, kBodyTolerance );

    const sw::ActionMotorInput hold = ActionPlatformerBodyTestUtil::makeGrappleInput( false, true );
    for ( int32 tick = 0; tick < 40; ++tick )
    {
        body.update( map, terrain, hold, sw::GameSeconds{ kBodyStep } );
        SW_EXPECT_TRUE( sw::float2::getDistance( body.getPosition(), ActionPlatformerBodyTestUtil::getAnchor( body ) ) <= rope + kBodyTolerance );
        SW_EXPECT_TRUE( body.getVelocity().getLength() <= sw::ActionMotorDef{}._grappleMaxSpeed + kBodyTolerance );
    }
    SW_EXPECT_TRUE( body.getPosition()._x > 3.5f ); // 중력이 진자를 움직였다

    const sw::float2 positionBefore = body.getPosition();
    const sw::float2 velocityBefore = body.getVelocity();
    SW_EXPECT_TRUE( velocityBefore.getLength() > 1.0f );
    body.update( map, terrain, sw::ActionMotorInput{}, sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::GrappleReleased ) );
    SW_EXPECT_NEAR( positionBefore._x, body.getPosition()._x, kBodyTolerance );
    SW_EXPECT_NEAR( velocityBefore._x, body.getVelocity()._x, kBodyTolerance );
    SW_EXPECT_NEAR( velocityBefore._y, body.getVelocity()._y, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 지점이 없을 때 벽 겉면 걸기를 켠 몸은 머리 위 벽에 걸고, 끈 몸은 걸지 않는다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, GrappleHooksAnySolidSurfaceWhenTheBodyAllowsIt )
{
    for ( const bool bAnySurface : { false, true } )
    {
        sw::string catalogXML( kBodyCatalogXML );
        if ( bAnySurface )
            catalogXML.insert( catalogXML.find( "<Grading>" ), "<Body grappleAnySurface=\"true\"/>" );
        sw::ActionPlatformerCatalog catalog;
        SW_REQUIRE_TRUE( catalog.loadFromDetachedText( catalogXML, "ActionPlatformerBodyTest" ) );
        sw::PlatformTileMap   map;
        sw::ActionTerrainGrid terrain;
        SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kOpenRoom, 1.0f, sw::float2{}, map ) );
        sw::ActionPlatformerMotor body;
        body.initialize( catalog );
        body.setPosition( sw::float2{ 2.0f, 5.5f } ); // 갈고리 지점은 6 m 밖, 위 벽은 5.5 m 위
        body.update( map, terrain, ActionPlatformerBodyTestUtil::makeGrappleInput( true, true ), sw::GameSeconds{ kBodyStep } );
        SW_EXPECT_TRUE( ( body.getMode() == sw::ActionMoveMode::Grapple ) == bAnySurface );
        if ( bAnySurface )
            SW_EXPECT_NEAR( 11.0f, ActionPlatformerBodyTestUtil::getAnchor( body )._y, 0.26f );
    }
}

/**
 * @brief [ActionPlatformerBodyTest] 활공 중에 걸면 활공 설정이 풀리고, 누르자마자 뗀 틱은 걸고 바로 놓는다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, GrappleFromGlideRestoresSettings )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kOpenRoom, 1.0f, sw::float2{}, map ) );
    const sw::PlatformerSettings& motorSettings = catalog.getMotorSettings();
    sw::ActionPlatformerMotor      body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 3.5f, 6.5f } );
    body.update( map, terrain, ActionPlatformerBodyTestUtil::makeGlideInput(), sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( body.getMode() == sw::ActionMoveMode::Glide );

    body.update( map, terrain, ActionPlatformerBodyTestUtil::makeGrappleInput( true, false ), sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::GlideEnded ) );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::GrappleAttached ) );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::GrappleReleased ) );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_NEAR( motorSettings._maxFallSpeed, ActionPlatformerBodyTestUtil::getMotor( body ).getSettings()._maxFallSpeed, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 드릴은 앞에 흙이 있을 때만 들어가고, 흙을 지나 튀어나오면 몸 상자가 흙에 걸치지 않게 칸 밖으로 옮겨 나온 속도로 기반 몸에 돌아간다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, DrillEntersOnlyTowardDirtAndExitsOutsideTheTile )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kDirtRoom, 1.0f, sw::float2{}, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );
    const sw::ActionMotorInput right = ActionPlatformerBodyTestUtil::makeDrillInput( 1.0f, 0.0f );

    body.setPosition( sw::float2{ 3.5f, 2.5f } ); // 앞으로 0.65 를 봐도 빈 칸
    body.update( map, terrain, right, sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );

    body.setPosition( sw::float2{ 4.5f, 2.5f } );
    body.update( map, terrain, right, sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( body.getMode() == sw::ActionMoveMode::Drill );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::DrillEntered ) );
    SW_EXPECT_NEAR( 11.0f, body.getVelocity()._x, kBodyTolerance );

    SW_REQUIRE_TRUE( ActionPlatformerBodyTestUtil::runUntilEvent( body, map, terrain, right, sw::ActionMotorEvent::DrillExited, 40 ) );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_FALSE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::DrillJumped ) );
    SW_EXPECT_NEAR( 8.0f + 0.35f + 0.001f, body.getPosition()._x, kBodyTolerance ); // 칸 x 8 왼쪽 + 몸 반폭 + 틈
    SW_EXPECT_NEAR( 2.5f, body.getPosition()._y, kBodyTolerance );
    SW_EXPECT_NEAR( 11.0f, body.getVelocity()._x, kBodyTolerance );
    SW_EXPECT_NEAR( 0.0f, body.getVelocity()._y, kBodyTolerance );
    SW_EXPECT_NEAR( body.getPosition()._x, ActionPlatformerBodyTestUtil::getMotor( body ).getPosition()._x, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 위로 튀어나오며 점프를 누르고 있으면 도약 속도를 받고, 빠져나온 위쪽 칸 밖에 놓인다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, DrillExitWithJumpLaunchesUpward )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kDirtRoom, 1.0f, sw::float2{}, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 6.5f, 2.5f } );

    sw::ActionMotorInput up = ActionPlatformerBodyTestUtil::makeDrillInput( 0.0f, 1.0f );
    up._motor._bJumpHeld   = SW_TRUE;
    SW_REQUIRE_TRUE( ActionPlatformerBodyTestUtil::runUntilEvent( body, map, terrain, up, sw::ActionMotorEvent::DrillExited, 40 ) );
    SW_EXPECT_TRUE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::DrillJumped ) );
    SW_EXPECT_NEAR( 6.5f, body.getPosition()._x, kBodyTolerance );
    SW_EXPECT_NEAR( 4.0f + 0.45f + 0.001f, body.getPosition()._y, kBodyTolerance );
    SW_EXPECT_NEAR( 16.0f, body.getVelocity()._y, kBodyTolerance ); // 나오는 속도 11 보다 도약 16 이 크다
}

/**
 * @brief [ActionPlatformerBodyTest] 흙에 닿기 전에 돌아서면 찾기 시간이 다 되어 드릴을 그만두고 절반 속도로 돌아간다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, DrillAbortsWhenItNeverReachesDirt )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kDirtRoom, 1.0f, sw::float2{}, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 4.5f, 2.5f } );
    body.update( map, terrain, ActionPlatformerBodyTestUtil::makeDrillInput( 1.0f, 0.0f ), sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( body.getMode() == sw::ActionMoveMode::Drill );

    SW_REQUIRE_TRUE( ActionPlatformerBodyTestUtil::runUntilEvent( body, map, terrain, ActionPlatformerBodyTestUtil::makeDrillInput( -1.0f, 0.0f ), sw::ActionMotorEvent::DrillAborted, 20 ) );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_NEAR( -5.5f, body.getVelocity()._x, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 결함: 흙에 닿기 전에 바위에 막히면 찾기 시간이 멈춰 드릴 모드에 영영 갇혔다. 막혀 있어도 시간이 흘러 그만둔다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, DrillBlockedByRockBeforeDirtStillAborts )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kRockBeforeDirtRoom, 0.5f, sw::float2{}, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 1.95f, 1.25f } );

    const sw::ActionMotorInput right = ActionPlatformerBodyTestUtil::makeDrillInput( 1.0f, 0.0f );
    body.update( map, terrain, right, sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( body.getMode() == sw::ActionMoveMode::Drill );
    SW_EXPECT_NEAR( 1.95f, body.getPosition()._x, kBodyTolerance ); // 바위에 막혀 움직이지 않는다

    SW_REQUIRE_TRUE( ActionPlatformerBodyTestUtil::runUntilEvent( body, map, terrain, right, sw::ActionMotorEvent::DrillAborted, 20 ) );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
    SW_EXPECT_NEAR( 1.95f, body.getPosition()._x, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 흙 안에서 바위를 만나면 그만두지 않고 멈춰 있다가, 방향을 바꾸면 빠져나온다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, DrillInsideDirtWaitsAtRock )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kDirtThenRockRoom, 1.0f, sw::float2{}, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 4.5f, 2.5f } );

    const sw::ActionMotorInput right = ActionPlatformerBodyTestUtil::makeDrillInput( 1.0f, 0.0f );
    for ( int32 tick = 0; tick < 60; ++tick )
    {
        body.update( map, terrain, right, sw::GameSeconds{ kBodyStep } );
        SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Drill );
        SW_EXPECT_FALSE( ActionPlatformerBodyTestUtil::hasEvent( body, sw::ActionMotorEvent::DrillAborted ) );
    }
    SW_EXPECT_TRUE( body.getPosition()._x < 8.0f );
    SW_EXPECT_TRUE( body.getPosition()._x > 7.5f );

    SW_REQUIRE_TRUE( ActionPlatformerBodyTestUtil::runUntilEvent( body, map, terrain, ActionPlatformerBodyTestUtil::makeDrillInput( -1.0f, 0.0f ), sw::ActionMotorEvent::DrillExited, 40 ) );
    SW_EXPECT_NEAR( 5.0f - 0.35f - 0.001f, body.getPosition()._x, kBodyTolerance );
    SW_EXPECT_NEAR( -11.0f, body.getVelocity()._x, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 드릴 · 갈고리 · 활공 중에 쓰고 읽어도 원본과 같이 움직이고, 활공이면 활공 설정을 다시 건다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, StateRoundTripResumesEveryMode )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kDirtRoom, 1.0f, sw::float2{}, map ) );
    const sw::ActionMotorDef& bodySettings = catalog.getActionMotorSettings();

    sw::ActionPlatformerMotor drilling;
    drilling.initialize( catalog );
    drilling.setPosition( sw::float2{ 4.5f, 2.5f } );
    const sw::ActionMotorInput right = ActionPlatformerBodyTestUtil::makeDrillInput( 1.0f, 0.0f );
    for ( int32 tick = 0; tick < 5; ++tick )
    {
        drilling.update( map, terrain, right, sw::GameSeconds{ kBodyStep } );
    }
    SW_REQUIRE_TRUE( drilling.getMode() == sw::ActionMoveMode::Drill );

    sw::Archive written;
    drilling.writeState( written );
    sw::ActionPlatformerMotor restored;
    restored.initialize( catalog );
    sw::Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( restored.getMode() == sw::ActionMoveMode::Drill );
    for ( int32 tick = 0; tick < 30; ++tick )
    {
        drilling.update( map, terrain, right, sw::GameSeconds{ kBodyStep } );
        restored.update( map, terrain, right, sw::GameSeconds{ kBodyStep } );
        SW_EXPECT_TRUE( drilling.getMode() == restored.getMode() );
        SW_EXPECT_NEAR( drilling.getPosition()._x, restored.getPosition()._x, kBodyTolerance );
        SW_EXPECT_EQUAL( sw::test::ReflectedFieldRead::read<uint32>( drilling, kEventsField ), sw::test::ReflectedFieldRead::read<uint32>( restored, kEventsField ) );
    }

    sw::ActionPlatformerMotor gliding;
    gliding.initialize( catalog );
    gliding.setPosition( sw::float2{ 2.5f, 5.0f } );
    gliding.update( map, terrain, ActionPlatformerBodyTestUtil::makeGlideInput(), sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( gliding.getMode() == sw::ActionMoveMode::Glide );
    sw::Archive glideWritten;
    gliding.writeState( glideWritten );
    sw::ActionPlatformerMotor glideRestored;
    glideRestored.initialize( catalog );
    sw::Archive glideReading( glideWritten.getData(), glideWritten.getSize() );
    SW_REQUIRE_TRUE( glideRestored.readState( glideReading ) );
    SW_EXPECT_TRUE( glideRestored.getMode() == sw::ActionMoveMode::Glide );
    SW_EXPECT_NEAR( bodySettings._glideFallSpeed, ActionPlatformerBodyTestUtil::getMotor( glideRestored ).getSettings()._maxFallSpeed, kBodyTolerance );
}

/**
 * @brief [ActionPlatformerBodyTest] 결함: NaN 위치 · 줄 끝을 받아들였다. 모르는 모드 · 음수 줄 · 깨진 표시 · 잘린 바이트와 함께 거절하고 몸을 그대로 둔다
 */
SW_TEST_CASE( ActionPlatformerBodyTest, ReadRejectsBrokenBytes )
{
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kBodyCatalogXML, "ActionPlatformerBodyTest" ) );
    sw::ActionPlatformerMotor source;
    source.initialize( catalog );
    source.setPosition( sw::float2{ 1.0f, 2.0f } );
    sw::Archive written;
    source.writeState( written );

    // 리플렉션 머리 뒤 위치(8) 속도(8) 밧줄 끝(8) 길이(4) 드릴 시간(4) 벽 달리기 시간(4) 벽 달리기 씀(1) 모드(열거는 int64, 8) 흙 안 표시(1), 다음이 기반 몸(안쪽 구조체, 머리 없음)이다.
    const size_t size       = static_cast<size_t>( written.getSize() );
    const size_t positionAt = sw::StateIO::kReflectedHeaderBytes;
    const size_t ropeAt     = positionAt + 3 * sizeof( sw::float2 );
    const size_t modeAt     = ropeAt + sizeof( float32 ) + 4 + 4 + 1;
    const size_t dirtAt     = modeAt + sizeof( int64 );
    SW_REQUIRE_TRUE( size > dirtAt + 1 );

    sw::ActionPlatformerMotor target;
    target.initialize( catalog );
    target.setPosition( sw::float2{ 7.0f, 7.0f } );
    const auto expectRejected = [&]( size_t offset, const void* pValue, size_t valueSize )
    {
        sw::vector<uint8> listByte( written.getData(), written.getData() + size );
        sw::Memory::copy( listByte.data() + offset, pValue, valueSize );
        sw::Archive reading( listByte.data(), listByte.size() );
        SW_EXPECT_FALSE( target.readState( reading ) );
        SW_EXPECT_NEAR( 7.0f, target.getPosition()._x, kBodyTolerance );
    };

    const int64   badMode      = 9;
    const uint8   badFlag      = 2;
    const float32 nan          = std::numeric_limits<float32>::quiet_NaN();
    const float32 infinity     = std::numeric_limits<float32>::infinity();
    const float32 negativeRope = -1.0f;
    expectRejected( modeAt, &badMode, sizeof( badMode ) );
    expectRejected( dirtAt, &badFlag, sizeof( badFlag ) );
    expectRejected( positionAt, &nan, sizeof( nan ) );                                  // 위치
    expectRejected( positionAt + sizeof( sw::float2 ), &infinity, sizeof( infinity ) ); // 속도
    expectRejected( positionAt + 2 * sizeof( sw::float2 ), &nan, sizeof( nan ) );       // 밧줄 끝
    expectRejected( ropeAt, &negativeRope, sizeof( negativeRope ) );
    expectRejected( ropeAt, &nan, sizeof( nan ) );

    sw::Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( target.readState( truncated ) );
    SW_EXPECT_NEAR( 7.0f, target.getPosition()._x, kBodyTolerance );

    sw::Archive whole( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( target.readState( whole ) );
    SW_EXPECT_NEAR( 1.0f, target.getPosition()._x, kBodyTolerance );
}

/** @brief [ActionPlatformerBodyTest] 움직임 규칙(`<Motor>`) 없는 카탈로그와 칸이 빠진 규칙 줄은 로드가 실패한다 — 몸이 C++ 기본값으로 열리지 않는다(감사 K-4) */
SW_TEST_CASE( ActionPlatformerBodyTest, CatalogWithoutMotorIsRefused )
{
    SW_EXPECT_LOG( "ActionPlatformerCatalog.MotorMissing" );
    SW_EXPECT_LOG( "ActionPlatformerCatalog.MotorInvalid" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    sw::ActionPlatformerCatalog bare;
    SW_EXPECT_FALSE( bare.loadFromDetachedText( R"(<ActionPlatformer><Grading><Grade id="S" min="90"/></Grading></ActionPlatformer>)", "ActionPlatformerBodyTest" ) );
    sw::ActionPlatformerCatalog partial;
    SW_EXPECT_FALSE( partial.loadFromDetachedText( R"(<ActionPlatformer><Motor runSpeed="7"/><Grading><Grade id="S" min="90"/></Grading></ActionPlatformer>)", "ActionPlatformerBodyTest" ) );
}

/** @brief [ActionPlatformerBodyTest] 걸린 채 점프를 누르면 줄이 감겨 지점 쪽으로 당겨 붙고, 최소 길이에서 멈춘다 */
SW_TEST_CASE( ActionPlatformerBodyTest, GrappleReelPullsTowardTheAnchor )
{
    sw::string xml = kBodyCatalogXML;
    const size_t at = xml.find( "  <Grading>" );
    xml.insert( at, "  <Body grappleReelSpeed=\"6\"/>\n" );
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( xml, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kOpenRoom, 1.0f, sw::float2{ 0.0f, 0.0f }, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 6.5f, 4.5f } );
    body.update( map, terrain, ActionPlatformerBodyTestUtil::makeGrappleInput( true, true ), sw::GameSeconds{ kBodyStep } );
    SW_REQUIRE_TRUE( body.getMode() == sw::ActionMoveMode::Grapple );
    const float32       startHeight = body.getPosition()._y;
    sw::ActionMotorInput reel        = ActionPlatformerBodyTestUtil::makeGrappleInput( false, true );
    reel._motor._bJumpHeld          = SW_TRUE;
    for ( int32 step = 0; step < 120; ++step )
    {
        body.update( map, terrain, reel, sw::GameSeconds{ kBodyStep } );
    }
    SW_EXPECT_TRUE( body.getPosition()._y > startHeight + 2.0f );
    SW_EXPECT_NEAR( catalog.getActionMotorSettings()._grappleMinLength, ActionPlatformerBodyTestUtil::getRopeLength( body ), kBodyTolerance );
}

/** @brief [ActionPlatformerBodyTest] 벽 쪽을 누른 채 점프를 누르고 있으면 점프 끝에서 벽을 더 달려 오른다. 손을 떼면 기반 몸으로 돌아간다 */
SW_TEST_CASE( ActionPlatformerBodyTest, WallRunClimbsAfterTheJump )
{
    sw::string xml = kBodyCatalogXML;
    xml.insert( xml.find( "  <Grading>" ), "  <Body wallRunSpeed=\"6\" wallRunTime=\"0.6\"/>\n" );
    sw::ActionPlatformerCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( xml, "ActionPlatformerBodyTest" ) );
    sw::PlatformTileMap   map;
    sw::ActionTerrainGrid terrain;
    SW_REQUIRE_TRUE( terrain.loadFromDetachedText( kOpenRoom, 1.0f, sw::float2{ 0.0f, 0.0f }, map ) );
    sw::ActionPlatformerMotor body;
    body.initialize( catalog );
    body.setPosition( sw::float2{ 10.6f, 1.46f } ); // 오른쪽 벽(x 11) 바로 앞
    sw::ActionMotorInput input;
    body.update( map, terrain, input, sw::GameSeconds{ kBodyStep } ); // 바닥에 선다(서지 않으면 첫 점프가 벽 점프가 된다)
    input._motor._move         = sw::float2{ 1.0f, 0.0f };
    input._motor._bJumpHeld    = SW_TRUE;
    input._motor._bJumpPressed = SW_TRUE;
    body.update( map, terrain, input, sw::GameSeconds{ kBodyStep } );
    input._motor._bJumpPressed = SW_FALSE;
    bool    bRan               = false;
    float32 highest            = 0.0f;
    for ( int32 step = 0; step < 90; ++step )
    {
        body.update( map, terrain, input, sw::GameSeconds{ kBodyStep } );
        bRan    = bRan || body.getMode() == sw::ActionMoveMode::WallRun;
        highest = sw::MathUtil::max( highest, body.getPosition()._y );
    }
    SW_EXPECT_TRUE( bRan );
    SW_EXPECT_TRUE( highest > 6.0f ); // 점프 높이 3.2 만으로는 닿지 않는다
    input._motor._bJumpHeld = SW_FALSE;
    body.update( map, terrain, input, sw::GameSeconds{ kBodyStep } );
    SW_EXPECT_TRUE( body.getMode() == sw::ActionMoveMode::Normal );
}

SW_TEST_FILE_END()
