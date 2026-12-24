/**
 * @file TestSteppedFrameEvents.cpp
 * @brief 배속 프레임의 한 번만 쓰는 값(`SteppedFrameEvents`, `Engine::advanceGameStep` 이 쓴다)
 */
#include "pch.h"

#include "Engine/Base/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/System/Launch/SteppedFrameEvents.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestSteppedFrameEvents )

using namespace sw;

/**
 * @brief [SteppedFrameEventsTest] 눌림과 실제 경과는 첫 걸음에만 주고, 마지막 걸음 뒤에 되돌려 UI 가 본다
 * @details 변이: 걸음마다 겹쳐 가리면 한 번의 되돌리기로 돌아오지 않는다.
 */
SW_TEST_CASE( SteppedFrameEventsTest, EdgesAndElapsedTimeAreConsumedOncePerFrame )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( input.initialize( sw::test::InputTestUtil::makeSettings() ) );
    KeyboardDevice* pKeyboard = input.getKeyboard();
    SW_REQUIRE_TRUE( pKeyboard != nullptr );
    InputMap&           map = input.getInputMap();
    const hashed_string jump( "Jump" );
    map.bind( jump, Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::A ) ) );
    input.beginFrame( RealSeconds{ 0.016f } );
    GameTimeScaleSubsystem timeScale;
    timeScale.setUnscaledDeltaTime( RealSeconds{ 0.016f } );
    SteppedFrameEvents events;

    events.consume( &input, timeScale ); // 첫 걸음 뒤
    events.consume( &input, timeScale ); // 둘째 걸음 뒤
    SW_EXPECT_FALSE( pKeyboard->wasKeyPressed( Key::A ) );
    SW_EXPECT_TRUE( pKeyboard->isKeyDown( Key::A ) );
    SW_EXPECT_FALSE( map.wasActionTriggered( jump ) ); // 게임은 액션으로 읽는다
    SW_EXPECT_EQUAL( 0.0f, timeScale.getUnscaledDeltaTime().count() );

    events.restore( &input, timeScale, RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( pKeyboard->wasKeyPressed( Key::A ) );
    SW_EXPECT_TRUE( map.wasActionTriggered( jump ) );
    SW_EXPECT_EQUAL( 0.016f, timeScale.getUnscaledDeltaTime().count() );
    events.restore( &input, timeScale, RealSeconds{ 0.016f } ); // 걸음이 없던 프레임 — 되돌릴 것이 없다

    input.endFrame();
    input.shutdown();
}

SW_TEST_FILE_END()
