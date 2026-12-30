// UIInputConsumptionTest · UIInputRouterTest — UI 가 쓴 물리 입력이 뗄 때까지 게임에 보이지 않는 규칙, 마지막으로 쓴 장치로 입력 방식을 정하는 규칙(nogpu).
#include "pch.h"

#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/KeyboardDevice.h"
#include "Engine/Platform/Input/Device/MouseDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputTriggerEvaluator.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/System/Config/InputSettings.h"
#include "Engine/UI/Input/UIActionGlyphSource.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/WidgetTree/UIReply.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestUIInputConsumption )

using namespace sw;

namespace
{
    /** @struct UIInputRouterTestAccess @brief `UIInputRouter` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIInputRouterTestAccess
    {
        static constexpr const utf8* kTryGetInputMode = "tryGetInputMode";

        static bool tryGetInputMode( const RawInputEvent& rawEvent, const InputSettings& settings, UIInputMode& outMode ) { return test::ReflectedMethod<bool( const RawInputEvent&, const InputSettings&, UIInputMode& )>::callStatic<UIInputRouter>( kTryGetInputMode, rawEvent, settings, outMode ); }
    };

    /** @struct UIInputConsumptionTestAccess @brief `UIInputRouter::Consumption` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIInputConsumptionTestAccess
    {
        static constexpr const utf8* kIsSlotConsumed = "isSlotConsumed";

        static constexpr const utf8* kHasConsumedInput = "hasConsumedInput";

        static bool isSlotConsumed( const UIInputRouter::Consumption& self, const InputKey& slot ) { return test::ReflectedMethod<bool( const InputKey& )>::call( self, kIsSlotConsumed, slot ); }
        static bool hasConsumedInput( const UIInputRouter::Consumption& self ) { return test::ReflectedMethod<bool()>::call( self, kHasConsumedInput ); }
    };

    /** @brief 창 없이 장치 상태만 쓰는 입력 관리자와, 소비할 액션 하나가 든 맵입니다. */
    struct UIConsumptionScene
    {
        InputSubsystem             _input;
        InputMap                   _map;
        UIInputRouter::Consumption _consumption;
        const hashed_string        _action{ "Accept" };

        UIConsumptionScene() { SW_EXPECT_TRUE( InputSubsystemTestAccess::initialize( _input, sw::test::InputTestUtil::makeSettings() ) ); }
        ~UIConsumptionScene() { InputSubsystemTestAccess::shutdown( _input ); }

        void setKey( Key key, bool bDown ) const { _input.getKeyboard()->setKeyDown( key, bDown ); }
        bool isConsumed() const { return _consumption.isActionConsumed( _map, _input, _action ); }
    };
} // namespace

/** @brief [UIInputConsumptionTest] 지금 눌린 슬롯만 소비한다. 뗀 프레임까지 소비로 남고 그 다음 update 에서 빠진다 */
SW_TEST_CASE( UIInputConsumptionTest, HeldSlotStaysConsumedUntilAfterRelease )
{
    UIConsumptionScene scene;
    scene._map.editDef()->bind( scene._action, Key::Enter, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    scene._consumption.consumeAction( scene._map, scene._input, scene._action ); // 눌리지 않았으니 적을 것이 없다
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::hasConsumedInput( scene._consumption ) );
    SW_EXPECT_FALSE( scene.isConsumed() );

    scene.setKey( Key::Enter, true );
    scene._consumption.consumeAction( scene._map, scene._input, scene._action );
    SW_EXPECT_TRUE( scene.isConsumed() );
    scene._consumption.update( scene._input ); // 아직 누르고 있다
    SW_EXPECT_TRUE( scene.isConsumed() );

    scene.setKey( Key::Enter, false );
    scene._consumption.update( scene._input ); // 뗀 프레임: 뗌으로 발화하는 액션도 막는다
    SW_EXPECT_TRUE( scene.isConsumed() );
    scene._consumption.update( scene._input );
    SW_EXPECT_FALSE( scene.isConsumed() );
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::hasConsumedInput( scene._consumption ) );
}

/** @brief [UIInputConsumptionTest] 같은 액션의 소비되지 않은 다른 키를 함께 누르면 게임에 보인다 */
SW_TEST_CASE( UIInputConsumptionTest, FreeBindingKeepsTheActionVisible )
{
    UIConsumptionScene scene;
    scene._map.editDef()->bind( scene._action, Key::Enter, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    scene._map.editDef()->bind( scene._action, Key::Space, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    scene.setKey( Key::Enter, true );
    scene._consumption.consumeAction( scene._map, scene._input, scene._action );
    SW_EXPECT_TRUE( scene.isConsumed() );
    SW_EXPECT_TRUE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, InputKey::fromKey( Key::Enter ) ) );
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, InputKey::fromKey( Key::Space ) ) );

    scene.setKey( Key::Space, true );
    SW_EXPECT_FALSE( scene.isConsumed() );
}

/** @brief [UIInputConsumptionTest] 조합 키는 트리거만 소비한다(수정 키를 소비하면 달리기 Shift 가 묶인다). 맵이 달라도 슬롯으로 비교한다 */
SW_TEST_CASE( UIInputConsumptionTest, ChordConsumesOnlyTheTrigger )
{
    UIConsumptionScene scene;
    scene._map.editDef()->bindChord( scene._action, Key::LeftShift, Key::Tab, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    scene.setKey( Key::LeftShift, true );
    scene.setKey( Key::Tab, true );
    scene._consumption.consumeAction( scene._map, scene._input, scene._action );
    SW_EXPECT_TRUE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, InputKey::fromKey( Key::Tab ) ) );
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, InputKey::fromKey( Key::LeftShift ) ) );

    InputMap            gameMap;
    const hashed_string gameAction( "GameTab" );
    const hashed_string runAction( "Run" );
    gameMap.editDef()->bind( gameAction, Key::Tab, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    gameMap.editDef()->bind( runAction, Key::LeftShift, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    SW_EXPECT_TRUE( scene._consumption.isActionConsumed( gameMap, scene._input, gameAction ) );
    SW_EXPECT_FALSE( scene._consumption.isActionConsumed( gameMap, scene._input, runAction ) );
}

/** @brief [UIInputConsumptionTest] 마우스 누름은 뗄 때까지 남고, 뗌은 이번 프레임만 막아 바로 다음 누름을 먹지 않는다 */
SW_TEST_CASE( UIInputConsumptionTest, MouseButtonEventLifetime )
{
    UIConsumptionScene scene;
    const InputKey     slot = InputKey::fromMouseButton( MouseButton::Left );
    UIPointerEvent     event;
    event._button = MouseButton::Left;
    event._type   = UIPointerEventType::Down;
    scene._input.getMouse()->setButtonDown( MouseButton::Left, true );
    scene._consumption.consumeMouseButton( event );
    scene._consumption.update( scene._input );
    SW_EXPECT_TRUE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, slot ) );

    event._type = UIPointerEventType::Up;
    scene._input.getMouse()->setButtonDown( MouseButton::Left, false );
    scene._consumption.consumeMouseButton( event );
    SW_EXPECT_TRUE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, slot ) ); // 뗀 프레임
    scene._consumption.update( scene._input );
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, slot ) );
}

/** @brief [UIInputConsumptionTest] 직접 소비한 슬롯은 clear 로 모두 풀린다. 뗀 프레임에 다시 소비하면 새 누름으로 남는다 */
SW_TEST_CASE( UIInputConsumptionTest, ConsumeSlotAndClear )
{
    UIConsumptionScene scene;
    const InputKey     slot = InputKey::fromKey( Key::Escape );
    scene._consumption.consumeSlot( slot );
    scene._consumption.update( scene._input ); // 눌리지 않았으니 뗀 것으로 적힌다
    SW_EXPECT_TRUE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, slot ) );
    scene._consumption.consumeSlot( slot ); // 다시 소비
    scene._consumption.update( scene._input );
    SW_EXPECT_TRUE( UIInputConsumptionTestAccess::isSlotConsumed( scene._consumption, slot ) );
    scene._consumption.clear();
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::hasConsumedInput( scene._consumption ) );
}

/** @brief [UIInputConsumptionTest] 기울인 스틱은 소비되고, 놓은 것으로 볼 기울기 아래로 돌아오면 풀린다. 살짝 기울인 스틱은 소비하지 않는다 */
SW_TEST_CASE( UIInputConsumptionTest, StickReleasesBelowTheThreshold )
{
    UIConsumptionScene scene;
    GamepadDevice*     pPad = scene._input.getGamepad( 0 );
    if ( pPad == nullptr )
        return; // 이 플랫폼에는 게임패드 장치가 없다
    pPad->setVirtualSession( true );
    pPad->setVirtualConnected( true );
    scene._map.editDef()->bindGamepadStick2D( scene._action, GamepadStick::Left, 0.15f, hashed_string( "Gameplay" ) );

    pPad->setAxis( sw::GamepadDevice::Axis::LeftX, 1.0f );
    SW_REQUIRE_TRUE( pPad->getLeftStick()._x > scene._input.getTriggerRules().getSettings()._uiStickReleaseMagnitude );
    scene._consumption.consumeAction( scene._map, scene._input, scene._action );
    SW_EXPECT_TRUE( scene.isConsumed() );
    scene._consumption.update( scene._input );
    SW_EXPECT_TRUE( scene.isConsumed() );

    pPad->setAxis( sw::GamepadDevice::Axis::LeftX, 0.0f );
    scene._consumption.update( scene._input );
    SW_EXPECT_FALSE( scene.isConsumed() );
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::hasConsumedInput( scene._consumption ) );

    scene._consumption.consumeAction( scene._map, scene._input, scene._action ); // 놓은 스틱은 적지 않는다
    SW_EXPECT_FALSE( UIInputConsumptionTestAccess::hasConsumedInput( scene._consumption ) );
    pPad->setVirtualSession( false );
}

/** @brief [UIInputRouterTest] 입력 방식 판단: 키 · 패드는 탐색, 마우스는 포인터다. 작은 스틱 떨림과 뗌은 방식을 가리키지 않는다 */
SW_TEST_CASE( UIInputRouterTest, RawEventsPointAtAMode )
{
    const InputSettings settings = sw::test::InputTestUtil::makeSettings();
    UIInputMode         mode     = UIInputMode::Pointer;
    SW_REQUIRE_TRUE( UIInputRouterTestAccess::tryGetInputMode( RawInputEvent::makeKeyDown( Key::A ), settings, mode ) );
    SW_EXPECT_TRUE( mode == UIInputMode::Navigation );
    SW_REQUIRE_TRUE( UIInputRouterTestAccess::tryGetInputMode( RawInputEvent::makeMouseMove( 1, 1 ), settings, mode ) );
    SW_EXPECT_TRUE( mode == UIInputMode::Pointer );
    SW_REQUIRE_TRUE( UIInputRouterTestAccess::tryGetInputMode( RawInputEvent::makeMouseButtonDown( MouseButton::Left ), settings, mode ) );
    SW_EXPECT_TRUE( mode == UIInputMode::Pointer );
    SW_EXPECT_FALSE( UIInputRouterTestAccess::tryGetInputMode( RawInputEvent::makeKeyUp( Key::A ), settings, mode ) );

    RawInputEvent axis;
    axis._type                            = RawInputEventType::GamepadAxis;
    axis._payload._gamepadData._axisValue = 0.1f;
    SW_EXPECT_FALSE( UIInputRouterTestAccess::tryGetInputMode( axis, settings, mode ) );
    axis._payload._gamepadData._axisValue = -0.9f;
    SW_REQUIRE_TRUE( UIInputRouterTestAccess::tryGetInputMode( axis, settings, mode ) );
    SW_EXPECT_TRUE( mode == UIInputMode::Navigation );
}

/** @brief [UIInputRouterTest] 프레임 안에서 마지막 장치가 정한다. 첫 커서 이벤트와 같은 자리 이동은 패드로 고른 방식을 지우지 않는다 */
SW_TEST_CASE( UIInputRouterTest, PollFollowsTheLastDeviceAndIgnoresStillCursor )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    UIInputRouter router;
    SW_REQUIRE_TRUE( router.initialize( input, AssetID{} ) );
    SW_EXPECT_TRUE( router.getInputMode() == UIInputMode::Pointer );
    SW_EXPECT_FALSE( router.setInputMode( UIInputMode::Pointer ) ); // 같으면 바뀌지 않는다
    SW_EXPECT_TRUE( router.setInputMode( UIInputMode::Navigation ) );

    UIInputMode mode = UIInputMode::Pointer;
    SW_REQUIRE_TRUE( input.postRawEvent( RawInputEvent::makeMouseMove( 10, 10 ) ) ); // 창이 뜰 때의 첫 이동: 위치만 기억한다
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_FALSE( router.pollInputMode( mode ) );
    SW_EXPECT_TRUE( mode == UIInputMode::Navigation );
    input.endFrame();

    SW_REQUIRE_TRUE( input.postRawEvent( RawInputEvent::makeMouseMove( 10, 10 ) ) ); // 같은 자리
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_FALSE( router.pollInputMode( mode ) );
    input.endFrame();

    SW_REQUIRE_TRUE( input.postRawEvent( RawInputEvent::makeMouseMove( 20, 10 ) ) );
    SW_REQUIRE_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::A ) ) );
    SW_REQUIRE_TRUE( input.postRawEvent( RawInputEvent::makeKeyUp( Key::A ) ) );
    SW_REQUIRE_TRUE( input.postRawEvent( RawInputEvent::makeMouseMove( 30, 10 ) ) );
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( router.pollInputMode( mode ) );
    SW_EXPECT_TRUE( mode == UIInputMode::Pointer );
    input.endFrame();

    router.shutdown();
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [UIInputRouterTest] 액션을 가진 맵은 게임 맵이 먼저이고, 게임 맵에 없는 액션은 UI 맵에서 찾는다 — 글리프 태그와 자동화 `Action` 단계가 같이 쓴다
 * @details 변이: `findActionMap` 이 게임 맵만 보면 `UI.Accept` 가 nullptr 이라 진다.
 */
SW_TEST_CASE( UIInputRouterTest, ActionLookupPrefersGameMapThenUIMap )
{
    UIConsumptionScene scene;
    scene._input.getInputMap().editDef()->bind( "Interact", Key::E, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    InputMap uiMap;
    uiMap.editDef()->bind( "Interact", Key::Enter, ActionTrigger::Pressed, hashed_string( "UI" ) );
    uiMap.editDef()->bind( "UI.Accept", Key::Enter, ActionTrigger::Pressed, hashed_string( "UI" ) );

    const UIActionGlyphSource maps{ &scene._input, &uiMap };
    SW_EXPECT_TRUE( maps.findActionMap( "Interact" ) == &scene._input.getInputMap() );
    SW_EXPECT_TRUE( maps.findActionMap( "UI.Accept" ) == &uiMap );
    SW_EXPECT_TRUE( maps.findActionMap( "Jump" ) == nullptr );
}

SW_TEST_FILE_END()
