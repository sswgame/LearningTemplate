// InputMapVirtualJoystickTest — 마우스로 끄는 가상 조이스틱의 앵커 · 반경 · 데드존(nogpu).
#include "pch.h"

#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestInputMapVirtualJoystick )

using namespace sw;

/**
 * @brief [InputMapVirtualJoystickTest] 버튼을 누른 자리가 중심이고, 반경(픽셀)만큼 끌면 1, 데드존 안은 0 이다. 떼면 중심을 잊는다
 * @details 반경 100 · 데드존 0.2 라 50 픽셀은 (0.5 - 0.2) / 0.8 = 0.375 다.
 */
SW_TEST_CASE( InputMapVirtualJoystickTest, AnchorIsWhereTheButtonWentDown )
{
    constexpr float32 kFrameSeconds = 1.0f / 60.0f;
    constexpr float32 kHalfRadius   = 0.375f;

    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    InputMap map;
    map.setInputSubsystem( &input );
    const hashed_string stick{ "Move" };
    map.editDef()->bindVirtualJoystick2D( stick, MouseButton::Left, 100.0f, 0.2f, hashed_string( "Gameplay" ) );

    // 마우스를 (x, y) 에 두고 버튼 상태를 정한 한 프레임을 돌아 축 값을 받는다.
    const auto runFrame = [&]( int32 x, int32 y, bool bDown ) -> float2
    {
        input.beginFrame( RealSeconds{ kFrameSeconds } );
        input.getMouse()->setPosition( x, y );
        input.getMouse()->setButtonDown( MouseButton::Left, bDown );
        map.update( kFrameSeconds );
        input.endFrame();
        return map.getVector2D( stick );
    };
    const auto expectAxis = []( const float2& value, float32 x, float32 y )
    {
        SW_EXPECT_NEAR( x, value._x, 1.0e-5f );
        SW_EXPECT_NEAR( y, value._y, 1.0e-5f );
    };

    expectAxis( runFrame( 200, 200, true ), 0.0f, 0.0f );
    expectAxis( runFrame( 250, 200, true ), kHalfRadius, 0.0f );
    expectAxis( runFrame( 200, 150, true ), 0.0f, -kHalfRadius ); // 화면 위쪽은 -y
    expectAxis( runFrame( 500, 200, true ), 1.0f, 0.0f );         // 반경 밖은 1 에 묶인다
    expectAxis( runFrame( 210, 200, true ), 0.0f, 0.0f );         // 데드존
    expectAxis( runFrame( 210, 200, false ), 0.0f, 0.0f );
    expectAxis( runFrame( 300, 300, true ), 0.0f, 0.0f ); // 새로 누른 자리가 중심이다
    expectAxis( runFrame( 350, 300, true ), kHalfRadius, 0.0f );

    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
