#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/AircraftComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/AircraftFlightDef.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAircraftFlight )
using namespace sw;

namespace
{
    /** @struct AircraftComponentTestAccess @brief `AircraftComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AircraftComponentTestAccess
    {
        static constexpr const utf8* kToAircraftInput = "toAircraftInput";

        static AircraftInput toAircraftInput( const ControlIntent& intent, const optional<int32>& rudderIndex ) { return test::ReflectedMethod<AircraftInput( const ControlIntent&, const optional<int32>& )>::callStatic<AircraftComponent>( kToAircraftInput, intent, rudderIndex ); }
    };

    constexpr float32 kGravity = 9.81f;
    constexpr float32 kStep    = 1.0f / 60.0f;
} // namespace

SW_TEST_CASE( AircraftFlightTest, RotorcraftHoversWithoutInputAndClimbsWithCollective )
{
    sw::AircraftFlightDef flight;
    flight._type                                        = sw::AircraftType::Rotorcraft;
    float32                                    throttle = 0.0f;
    const sw::AircraftFlightDef::PhysicsOutput hover    = flight.step( sw::AircraftInput{}, sw::AircraftFlightDef::Axes{}, sw::float3{}, kGravity, kStep, throttle );
    SW_EXPECT_NEAR( kGravity, hover._acceleration._y, 0.001f );
    SW_EXPECT_NEAR( 0.0f, hover._angularVelocity.getLength(), 0.001f );

    sw::AircraftInput up;
    up._lift                                         = 1.0f;
    const sw::AircraftFlightDef::PhysicsOutput climb = flight.step( up, sw::AircraftFlightDef::Axes{}, sw::float3{}, kGravity, kStep, throttle );
    SW_EXPECT_NEAR( kGravity + flight._climbAcceleration, climb._acceleration._y, 0.001f );
}

SW_TEST_CASE( AircraftFlightTest, FixedWingNeedsAirspeedForLiftAndControl )
{
    sw::AircraftFlightDef flight;
    flight._aero._liftCoefficient = 0.025f;
    float32           throttle    = 0.0f;
    sw::AircraftInput pull;
    pull._lift                                      = 1.0f;
    pull._pitch                                     = 1.0f;
    const sw::AircraftFlightDef::PhysicsOutput idle = flight.step( pull, sw::AircraftFlightDef::Axes{}, sw::float3{}, kGravity, kStep, throttle );
    SW_EXPECT_NEAR( flight._throttleRate * kStep, throttle, 0.0001f );
    SW_EXPECT_NEAR( 0.0f, idle._angularVelocity.getLength(), 0.001f ); // 멈춰 있으면 조종면이 듣지 않는다
    SW_EXPECT_NEAR( 0.0f, idle._acceleration._y, 0.001f );

    const sw::float3                           fast{ 0.0f, 0.0f, 25.0f };
    const sw::AircraftFlightDef::PhysicsOutput flying = flight.step( pull, sw::AircraftFlightDef::Axes{}, fast, kGravity, kStep, throttle );
    SW_EXPECT_TRUE( flying._acceleration._y > kGravity );
    SW_EXPECT_TRUE( flying._angularVelocity._x < 0.0f ); // 오른쪽 축 + 가 기수 내림이라 올림은 음수다
}

// 조종 부호: 오른쪽 기울임은 앞 축 음수, 기운 채 손을 놓으면 수평으로 되돌리고 그쪽으로 돈다.
SW_TEST_CASE( AircraftFlightTest, RollSignsAutoLevelAndBankTurn )
{
    sw::AircraftFlightDef flight;
    float32               throttle = 0.0f;
    const sw::float3      fast{ 0.0f, 0.0f, 25.0f };
    sw::AircraftInput     right;
    right._roll = 1.0f;
    SW_EXPECT_TRUE( flight.step( right, sw::AircraftFlightDef::Axes{}, fast, kGravity, kStep, throttle )._angularVelocity._z < 0.0f );

    sw::AircraftFlightDef::Axes tilted; // 오른쪽 날개가 30 도 내려갔다
    tilted._right                                    = sw::float3{ 0.866f, -0.5f, 0.0f };
    tilted._up                                       = sw::float3{ 0.5f, 0.866f, 0.0f };
    const sw::AircraftFlightDef::PhysicsOutput level = flight.step( sw::AircraftInput{}, tilted, fast, kGravity, kStep, throttle );
    SW_EXPECT_TRUE( level._angularVelocity._z > 0.0f ); // 왼쪽으로 되돌린다
    SW_EXPECT_TRUE( level._angularVelocity._y > 0.0f ); // 기운 쪽(오른쪽)으로 돈다
}

SW_TEST_CASE( AircraftFlightTest, IntentMapsStickAndRudder )
{
    sw::ControlIntent intent{};
    intent._move                  = sw::float2{ 0.5f, 1.0f };
    intent._moveUp                = -1.0f;
    intent._arrAnalog[1]          = 0.75f;
    const sw::AircraftInput input = AircraftComponentTestAccess::toAircraftInput( intent, sw::optional<int32>{ 1 } );
    SW_EXPECT_NEAR( -1.0f, input._pitch, 0.0001f ); // 앞으로 밀면 기수를 내린다
    SW_EXPECT_NEAR( 0.5f, input._roll, 0.0001f );
    SW_EXPECT_NEAR( -1.0f, input._lift, 0.0001f );
    SW_EXPECT_NEAR( 0.75f, input._yaw, 0.0001f );
    SW_EXPECT_NEAR( 0.0f, AircraftComponentTestAccess::toAircraftInput( intent, sw::nullopt )._yaw, 0.0001f );
}

SW_TEST_CASE( AircraftFlightTest, SpacecraftTranslatesOnThreeAxesAndHoldsHeight )
{
    sw::AircraftFlightDef flight;
    flight._type         = sw::AircraftType::Spacecraft;
    flight._thrust       = 10.0f;
    flight._hoverDamping = 2.0f;
    sw::AircraftInput input;
    input._surge     = 1.0f;
    float32 throttle = 0.0f;

    // 앞 추력 + 중력 상쇄, 입력 없는 옆 축의 속도는 죽인다
    const sw::AircraftFlightDef::PhysicsOutput step = flight.step( input, sw::AircraftFlightDef::Axes{}, sw::float3{ 1.0f, 0.0f, 0.0f }, 9.8f, 0.016f, throttle );
    SW_EXPECT_TRUE( step._acceleration._z > 9.9f );
    SW_EXPECT_TRUE( step._acceleration._y > 9.7f );
    SW_EXPECT_TRUE( step._acceleration._x < -1.9f );
}

SW_TEST_FILE_END()
