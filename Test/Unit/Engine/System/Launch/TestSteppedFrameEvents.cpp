/**
 * @file TestSteppedFrameEvents.cpp
 * @brief 배속 프레임의 엔진 걸음 — 한 번만 쓰는 값(`SteppedFrameEvents`)과 프레임을 닫은 걸음의 뒤(`Engine::advanceGameStep` · `SceneTick::Done`)
 */
#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Time/FrameClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Data/Asset/AssetStreamingQueueSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Rendering/Graphics/View/FrameViewports.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"
#include "Engine/System/Launch/Engine.h"
#include "Engine/System/Launch/SteppedFrameEvents.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Data/Asset/AssetStreamingQueueSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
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
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    KeyboardDevice* pKeyboard = input.getKeyboard();
    SW_REQUIRE_TRUE( pKeyboard != nullptr );
    InputMap&           map = input.getInputMap();
    const hashed_string jump( "Jump" );
    map.editDef()->bind( jump, Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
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
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [SteppedFrameEventsTest] 걸음 처리기가 닫은 프레임(`SceneTick::Done`)은 걸음 몫을 다시 돌지 않는다 — 그 걸음이 넣은 일은 다음 프레임까지 남는다
 * @details 기동하지 않은 `Engine` 이라 씬 · 이벤트 창구가 없다. 걸음 몫(`Engine::Frame::isGameStepDue` 를 보는 단계) 가운데 공용 범위의 에셋 스트리밍 완료로 잰다.
 *          변이: `Done` 프레임이 걸음 몫을 돌면 닫은 프레임에서 완료 콜백이 불린다.
 */
SW_TEST_CASE( SteppedFrameEventsTest, ClosedFrameDoesNotRunStepServicesAgain )
{
    AssetStreamingQueueSubsystem& queue = engine::EngineScopeUtil::getSubsystem<AssetStreamingQueueSubsystem>();
    queue.update(); // 남은 완료가 프레임당 상한을 먼저 채우지 않게 비운다

    uint32                  completionCount = 0;
    GameTimeScaleSubsystem& timeScale       = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>();
    timeScale.registerStepHandler( SW_DELEGATE_LAMBDA( GameStepHandlerDelegate, [&queue, &completionCount]()
    {
        const StreamingRequest request = queue.requestAssetData( "materials/default/default_material.material", Priority::Normal,
                                                                 SW_DELEGATE_LAMBDA( OnStreamingDataCompleteDelegate, [&completionCount]( string_view, bool, const vector<uint8>& )
        { ++completionCount; } ) );
        SW_EXPECT_TRUE( request.isValid() );
        // 읽기가 끝나 완료가 줄에 선 뒤에 닫는다 — 아직 읽는 중이면 아래 0 이 아무것도 재지 않는다
        SW_EXPECT_TRUE( sw::test::TestRunner::waitUntil( [&queue]()
        { return AssetStreamingQueueSubsystemTestAccess::getPendingCount( queue ) == 0; } ) );
        return GameStepFlow::EndFrame;
    } ) );
    const ScopeExit unregisterHandler{ [&timeScale]()
    { timeScale.unregisterStepHandler(); } }; // 엔진 서비스의 칸이라 지역을 잡은 콜백을 남기지 않는다

    Engine frameEngine;
    SW_EXPECT_TRUE( frameEngine.advanceGameStep( GameSeconds{ 0.016f } ) == GameStepFlow::EndFrame );
    frameEngine.update( GameSeconds{}, FrameViewports{}, ViewCameraProviderDelegate{}, SceneTick::Done );
    SW_EXPECT_EQUAL( 0u, completionCount );
    frameEngine.update( GameSeconds{ 0.016f }, FrameViewports{}, ViewCameraProviderDelegate{}, SceneTick::Run ); // 다음 프레임
    SW_EXPECT_EQUAL( 1u, completionCount );
}

SW_TEST_FILE_END()
