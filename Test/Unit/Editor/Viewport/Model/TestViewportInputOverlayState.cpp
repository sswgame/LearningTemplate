// 입력 오버레이 값 모으기(`ViewportInputOverlayState::gather`) — 패드 버튼이 오버레이 버튼 비트로, 패드가 없으면 가운데 · 0 · 뗌, 액션 목록은 요청할 때만.
#include "pch.h"

#include "Editor/Viewport/Model/ViewportInputOverlayState.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestViewportInputOverlayState )

SW_TEST_CASE( ViewportInputOverlayStateTest, PadButtonsBecomeOverlayButtonBits )
{
    sw::InputSubsystem input;
    SW_REQUIRE_TRUE( sw::InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    sw::GamepadDevice* pPad = input.getGamepad( 0 );
    if ( pPad == nullptr )
    {
        sw::InputSubsystemTestAccess::shutdown( input );
        SW_TEST_SKIP( "no gamepad device on this platform" );
    }
    pPad->setVirtualSession( true );
    pPad->setVirtualConnected( true );
    pPad->setButtonDown( sw::GamepadButton::B, true );
    pPad->setButtonDown( sw::GamepadButton::Y, true );

    sw::editor::ViewportInputOverlayState state;
    state._activeActions.push_back( "stale" );
    sw::editor::ViewportInputOverlayState::gather( input, false, state );

    SW_EXPECT_FALSE( state.isFaceButtonDown( sw::editor::ViewportOverlayFaceButton::A ) );
    SW_EXPECT_TRUE( state.isFaceButtonDown( sw::editor::ViewportOverlayFaceButton::B ) );
    SW_EXPECT_FALSE( state.isFaceButtonDown( sw::editor::ViewportOverlayFaceButton::X ) );
    SW_EXPECT_TRUE( state.isFaceButtonDown( sw::editor::ViewportOverlayFaceButton::Y ) );
    SW_EXPECT_TRUE( state._activeActions.empty() ); // 액션을 묻지 않으면 지난 목록도 비운다

    pPad->setButtonDown( sw::GamepadButton::B, false );
    pPad->setButtonDown( sw::GamepadButton::Y, false );
    pPad->setVirtualConnected( false );
    sw::editor::ViewportInputOverlayState::gather( input, true, state );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( state._faceButtonDownMask ) );
    SW_EXPECT_EQUAL( 0.0f, state._leftTrigger );
    SW_EXPECT_EQUAL( 0.0f, state._leftStick._x );
    sw::InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
