#include "pch.h"

#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestTouchDevice )

using namespace sw;

/** @brief [TouchDeviceTest] 손가락마다 눌림 · 엣지 · 위치가 따로이고, 범위 밖 번호는 무시합니다. */
SW_TEST_CASE( TouchDeviceTest, TracksEachPointerSeparately )
{
    TouchDevice touch;
    touch.onFrameBegin( 0.0f );
    touch.setPointerState( 1, 30, 40, true );
    SW_EXPECT_TRUE( touch.isControlDown( 1 ) );
    SW_EXPECT_TRUE( touch.wasControlPressed( 1 ) );
    SW_EXPECT_FALSE( touch.isControlDown( 0 ) );
    SW_EXPECT_EQUAL( 40, touch.getPointerPosition( 1 )._y );

    touch.onFrameBegin( 0.0f );
    touch.setPointerState( 1, 31, 41, true ); // 이동은 눌림 엣지가 아니다
    SW_EXPECT_FALSE( touch.wasControlPressed( 1 ) );
    SW_EXPECT_EQUAL( 31, touch.getPointerPosition( 1 )._x );

    touch.setPointerState( 1, 31, 41, false );
    SW_EXPECT_TRUE( touch.wasControlReleased( 1 ) );
    SW_EXPECT_FALSE( touch.isControlDown( 1 ) );

    touch.setPointerState( TouchDevice::kMaxPointerCount, 0, 0, true );
    SW_EXPECT_FALSE( touch.isControlDown( TouchDevice::kMaxPointerCount ) );
}

/** @brief [TouchDeviceTest] 종료 뒤 다시 초기화하면 `getTouch()` 가 새로 등록한 터치 장치를 가리킵니다(종료가 지운 장치를 가리키지 않는다). */
SW_TEST_CASE( TouchDeviceTest, ReinitializeCachesTheNewTouchDevice )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    InputSubsystemTestAccess::shutdown( input );
    SW_EXPECT_NULL( input.getTouch() );
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    SW_EXPECT_TRUE( input.getTouch() != nullptr && input.getTouch() == input.getDevice( InputDeviceType::Touch, 0 ) );
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [TouchDeviceTest] 입력 맵 슬롯은 `Touch.<손가락>` 글로 왕복합니다. */
SW_TEST_CASE( TouchDeviceTest, SlotTextRoundTrips )
{
    InputKey slot;
    SW_REQUIRE_TRUE( InputKey::tryParse( "Touch.2", slot ) );
    SW_EXPECT_TRUE( slot == InputKey::fromTouch( 2 ) );
    SW_EXPECT_EQUAL( string( "Touch.2" ), InputKey::toText( slot ) );
    SW_EXPECT_FALSE( InputKey::tryParse( "Touch.10", slot ) ); // 추적하는 손가락 밖이다
    SW_EXPECT_FALSE( InputKey::tryParse( "Touch.x", slot ) );
}

/** @brief [TouchDeviceTest] 원시 이벤트가 입력 관리자를 지나 장치에 닿습니다. 창이 낼 이벤트와 같은 길입니다. */
SW_TEST_CASE( TouchDeviceTest, RawEventsReachTheDevice )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( input.getTouch() != nullptr );

    input.postRawEvent( RawInputEvent::makeTouch( RawInputEventType::TouchDown, 0, 100, 200 ) );
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( input.getTouch()->isControlDown( 0 ) );
    SW_EXPECT_EQUAL( 200, input.getTouch()->getPointerPosition( 0 )._y );
    input.endFrame();

    input.postRawEvent( RawInputEvent::makeTouch( RawInputEventType::TouchMove, 0, 110, 210 ) );
    input.postRawEvent( RawInputEvent::makeTouch( RawInputEventType::TouchUp, 0, 110, 210 ) );
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_FALSE( input.getTouch()->isControlDown( 0 ) );
    SW_EXPECT_EQUAL( 110, input.getTouch()->getPointerPosition( 0 )._x );
    input.endFrame();

    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
