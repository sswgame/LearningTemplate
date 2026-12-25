#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/PlatformerMotor2D.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPlatformerDropThrough )

namespace
{
    struct PlatformerDropThroughTestUtil
    {
        static constexpr float32 kStep = 1.0f / 60.0f;

        /** @brief 바닥(윗면 y = 1) 위에 한 방향 발판(윗면 y = 4, x 1..5)이 떠 있습니다. 칸 크기 1, 원점 (0,0). */
        static sw::PlatformTileMap makeLedge()
        {
            sw::PlatformTileMap map;
            const bool          bLoaded = map.loadFromDetachedText( "......\n"
                                                                             "......\n"
                                                                             "......\n"
                                                                             ".----.\n"
                                                                             "......\n"
                                                                             "......\n"
                                                                             "######\n",
                                                                    1.0f, sw::float2{ 0.0f, 0.0f } );
            SW_EXPECT_TRUE( bLoaded );
            return map;
        }

        /** @brief 발이 @p footY 에 닿아 서 있는 몸입니다. */
        static sw::PlatformerMotor2D makeStanding( const sw::PlatformTileMap& map, float32 footY )
        {
            const sw::PlatformerSettings settings;
            sw::PlatformerMotor2D        motor;
            motor.setSettings( settings );
            motor.setPosition( sw::float2{ 3.0f, footY + settings._halfExtents._y } );
            motor.update( map, sw::PlatformerInput{}, sw::GameSeconds{ kStep } );
            return motor;
        }

        static float32 computeFootY( const sw::PlatformerMotor2D& motor ) { return motor.getPosition()._y - motor.getSettings()._halfExtents._y; }

        static sw::PlatformerInput makeDownJump()
        {
            sw::PlatformerInput input;
            input._move         = sw::float2{ 0.0f, -1.0f };
            input._bJumpPressed = SW_TRUE;
            input._bJumpHeld    = SW_TRUE;
            return input;
        }
    };
} // namespace

// 발판 위에서 아래 + 점프는 발판을 지나 아래 바닥에 선다.
SW_TEST_CASE( PlatformerDropThroughTest, DownJumpFallsThroughTheLedge )
{
    const sw::PlatformTileMap map   = PlatformerDropThroughTestUtil::makeLedge();
    sw::PlatformerMotor2D     motor = PlatformerDropThroughTestUtil::makeStanding( map, 4.0f );
    SW_REQUIRE_TRUE( motor.isGrounded() );

    motor.update( map, PlatformerDropThroughTestUtil::makeDownJump(), sw::GameSeconds{ PlatformerDropThroughTestUtil::kStep } );
    SW_EXPECT_FALSE( motor.hasEvent( sw::PlatformerEvent::kJumped ) );
    for ( int32 tick = 0; tick < 60; ++tick )
    {
        motor.update( map, sw::PlatformerInput{}, sw::GameSeconds{ PlatformerDropThroughTestUtil::kStep } );
    }
    SW_EXPECT_NEAR( 1.0f, PlatformerDropThroughTestUtil::computeFootY( motor ), 0.01f );
}

// 결함: 발밑을 보지 않고 내려가기로 판정해 벽 바닥에서 아래 + 점프의 누름이 사라졌다.
SW_TEST_CASE( PlatformerDropThroughTest, DownJumpOnSolidFloorStillJumps )
{
    const sw::PlatformTileMap map   = PlatformerDropThroughTestUtil::makeLedge();
    sw::PlatformerMotor2D     motor = PlatformerDropThroughTestUtil::makeStanding( map, 1.0f );
    SW_REQUIRE_TRUE( motor.isGrounded() );

    motor.update( map, PlatformerDropThroughTestUtil::makeDownJump(), sw::GameSeconds{ PlatformerDropThroughTestUtil::kStep } );
    SW_EXPECT_TRUE( motor.hasEvent( sw::PlatformerEvent::kJumped ) );
}

// 땅에서 아래만 누른 대시는 바닥에 막히지 않고 바라보는 쪽으로 간다.
SW_TEST_CASE( PlatformerDropThroughTest, DownDashOnTheGroundGoesForward )
{
    const sw::PlatformTileMap map   = PlatformerDropThroughTestUtil::makeLedge();
    sw::PlatformerMotor2D     motor = PlatformerDropThroughTestUtil::makeStanding( map, 1.0f );
    SW_REQUIRE_TRUE( motor.isGrounded() );

    sw::PlatformerInput input;
    input._move         = sw::float2{ 0.0f, -1.0f };
    input._bDashPressed = SW_TRUE;
    motor.update( map, input, sw::GameSeconds{ PlatformerDropThroughTestUtil::kStep } );
    SW_EXPECT_TRUE( motor.hasEvent( sw::PlatformerEvent::kDashed ) );
    SW_EXPECT_TRUE( motor.getVelocity()._x > 0.0f );
}

SW_TEST_FILE_END()
