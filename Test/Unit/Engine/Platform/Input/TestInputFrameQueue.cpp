/**
 * @file TestInputFrameQueue.cpp
 * @brief 입력 프레임 큐의 계약 테스트입니다 — 넣은 순서, 입력 프레임 번호, 가상 입력이 실제 입력과 같은 적용 길.
 * @details 에디터 UI 스레드 분리 2 단계의 경계다. 스레드는 아직 하나라 한 스레드에서 넣는 쪽과 적용하는 쪽을 차례로 밟는다.
 */
#include "pch.h"

#include "Engine/Platform/Input/DebugKeyActionsSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"
#include "Engine/Platform/Window/GenericWindow.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestInputFrameQueue )

using namespace sw;

// 셸 디버그 키(셰이더 · 게임 · 에디터 다시 읽기)는 게임이 멈춘 동안에도 눌린다. 게임 시간을 받으면 정지 중 입력 맵의 누르기 시간이 흐르지 않는다.
static_assert( std::is_invocable_v<decltype( &DebugKeyActionsSubsystem::update ), DebugKeyActionsSubsystem&, InputSubsystem&, RealSeconds> );
static_assert( std::is_invocable_v<decltype( &DebugKeyActionsSubsystem::update ), DebugKeyActionsSubsystem&, InputSubsystem&, GameSeconds> == false );
static_assert( std::is_invocable_v<decltype( &DebugKeyActionsSubsystem::update ), DebugKeyActionsSubsystem&, InputSubsystem&, float32> == false );

/** @brief [InputFrameQueueTest] 한 프레임에 넣은 이벤트는 넣은 순서대로 적용됩니다. */
SW_TEST_CASE( InputFrameQueueTest, AppliesEventsInPostOrder )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );

    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::B ) ) );
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeMouseMove( 10, 20 ) ) );
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::A ) ) );
    input.beginFrame( RealSeconds{ 0.016f } );

    const vector<RawInputEvent>& listEvent = input.getLastFrameEvents();
    SW_REQUIRE_EQUAL( size_t{ 3 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._type == RawInputEventType::KeyDown && listEvent[0]._payload._keyData._key == Key::B );
    SW_EXPECT_TRUE( listEvent[1]._type == RawInputEventType::MouseMove );
    SW_EXPECT_TRUE( listEvent[2]._type == RawInputEventType::KeyDown && listEvent[2]._payload._keyData._key == Key::A );
    input.endFrame();
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [InputFrameQueueTest] 뒤 입력 프레임 번호로 넣은 이벤트는 그 프레임에 적용되고, 지난 번호는 다음 프레임에 적용됩니다(한 프레임 지연 계약의 바탕). */
SW_TEST_CASE( InputFrameQueueTest, AppliesEachEventAtItsInputFrame )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    KeyboardDevice* pKeyboard = input.getKeyboard();
    SW_REQUIRE_TRUE( pKeyboard != nullptr );

    const uint32 firstFrame = InputSubsystemTestAccess::getCollectingInputFrame( input );
    SW_EXPECT_TRUE( InputSubsystemTestAccess::postRawEventAt( input, RawInputEvent::makeKeyDown( Key::A ), firstFrame + 1 ) ); // 다음 프레임 몫
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::B ) ) );                                              // 이번 프레임 몫

    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_EQUAL( firstFrame + 1, InputSubsystemTestAccess::getCollectingInputFrame( input ) );
    SW_EXPECT_TRUE( pKeyboard->isKeyDown( Key::B ) );
    SW_EXPECT_FALSE( pKeyboard->isKeyDown( Key::A ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, input.getLastFrameEvents().size() );
    input.endFrame();

    SW_EXPECT_TRUE( InputSubsystemTestAccess::postRawEventAt( input, RawInputEvent::makeKeyDown( Key::C ), firstFrame ) ); // 이미 지난 번호 — 다음 프레임에 적용
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( pKeyboard->wasKeyPressed( Key::A ) );
    SW_EXPECT_TRUE( pKeyboard->wasKeyPressed( Key::C ) );
    const vector<RawInputEvent>& listEvent = input.getLastFrameEvents();
    SW_REQUIRE_EQUAL( size_t{ 2 }, listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._payload._keyData._key == Key::A ); // 남겨 둔 칸이 그 뒤에 넣은 칸보다 앞이다
    SW_EXPECT_TRUE( listEvent[1]._payload._keyData._key == Key::C );
    input.endFrame();
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [InputFrameQueueTest] 한 프레임을 여러 게임 걸음으로 돌 때 가린 동안 눌림은 보이지 않고(누름 유지는 보인다), 겹쳐 가려도 마지막 되돌리기에 돌아온다
 */
SW_TEST_CASE( InputFrameQueueTest, HiddenFrameEdgesFireOnlyOnce )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    KeyboardDevice* pKeyboard = input.getKeyboard();
    SW_REQUIRE_TRUE( pKeyboard != nullptr );
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::A ) ) );
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( pKeyboard->wasKeyPressed( Key::A ) );

    input.hideFrameEdges();
    input.hideFrameEdges();
    SW_EXPECT_FALSE( pKeyboard->wasKeyPressed( Key::A ) );
    SW_EXPECT_TRUE( pKeyboard->isKeyDown( Key::A ) );
    input.restoreFrameEdges();
    SW_EXPECT_FALSE( pKeyboard->wasKeyPressed( Key::A ) );
    input.restoreFrameEdges();
    SW_EXPECT_TRUE( pKeyboard->wasKeyPressed( Key::A ) );

    input.endFrame();
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [InputFrameQueueTest] 가상 입력(시나리오 · 리플레이)은 실제 입력과 같은 적용 길을 지나 같은 장치 상태와 같은 프레임 이벤트를 남깁니다(가상 표시만 다르다). */
SW_TEST_CASE( InputFrameQueueTest, VirtualInputTakesTheSamePathAsRealInput )
{
    InputSubsystem realInput;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( realInput, sw::test::InputTestUtil::makeSettings() ) );
    SW_EXPECT_TRUE( realInput.postRawEvent( RawInputEvent::makeKeyDown( Key::A ) ) );
    realInput.beginFrame( RealSeconds{ 0.016f } );

    InputSubsystem     virtualInput;
    VirtualInputScript script;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( virtualInput, sw::test::InputTestUtil::makeSettings() ) );
    script.addEvent( 0, RawInputEvent::makeKeyDown( Key::A ) );
    Subscription attachment = virtualInput.attachVirtualInput( script, VirtualInputMode::Exclusive );
    virtualInput.beginFrame( RealSeconds{ 0.016f } );

    SW_EXPECT_TRUE( realInput.getKeyboard()->isKeyDown( Key::A ) && virtualInput.getKeyboard()->isKeyDown( Key::A ) );
    SW_EXPECT_TRUE( realInput.getKeyboard()->wasKeyPressed( Key::A ) && virtualInput.getKeyboard()->wasKeyPressed( Key::A ) );
    SW_REQUIRE_EQUAL( realInput.getLastFrameEvents().size(), virtualInput.getLastFrameEvents().size() );
    const RawInputEvent& realEvent    = realInput.getLastFrameEvents()[0];
    const RawInputEvent& virtualEvent = virtualInput.getLastFrameEvents()[0];
    SW_EXPECT_TRUE( realEvent._type == virtualEvent._type );
    SW_EXPECT_TRUE( realEvent._payload._keyData._key == virtualEvent._payload._keyData._key );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( realEvent._bSynthetic ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( virtualEvent._bSynthetic ) );

    realInput.endFrame();
    virtualInput.endFrame();
    attachment.reset();
    InputSubsystemTestAccess::shutdown( virtualInput );
    InputSubsystemTestAccess::shutdown( realInput );
}

/** @brief [InputFrameQueueTest] 배타 가상 입력은 OS 이벤트를 버리지만 에디터 UI 가 `postEditorRawEvent` 로 넘긴 이벤트는 남깁니다. */
SW_TEST_CASE( InputFrameQueueTest, ExclusiveVirtualInputKeepsEditorPostedEvents )
{
    InputSubsystem     input;
    VirtualInputScript script;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    Subscription attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive );

    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::A ) ) );       // OS 이벤트 — 버린다
    SW_EXPECT_TRUE( input.postEditorRawEvent( RawInputEvent::makeKeyDown( Key::B ) ) ); // 에디터 UI 이벤트 — 남는다
    input.beginFrame( RealSeconds{ 0.016f } );

    SW_EXPECT_FALSE( input.getKeyboard()->isKeyDown( Key::A ) );
    SW_EXPECT_TRUE( input.getKeyboard()->isKeyDown( Key::B ) );
    input.endFrame();
    attachment.reset();
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [InputKeyboardFocusTest] 쥔 주인들 가운데 우선순위가 가장 높은 쪽이 받고, 덮은 동안 아래 주인이 놓아도 없는 주인에게 돌아가지 않습니다(놓는 순서와 무관). */
SW_TEST_CASE( InputKeyboardFocusTest, HighestClaimReceives )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    Subscription textField = input.claimKeyboardFocus( InputKeyboardFocus::UI );
    Subscription console   = input.claimKeyboardFocus( InputKeyboardFocus::DevConsole );
    SW_EXPECT_TRUE( input.getKeyboardFocus() == InputKeyboardFocus::DevConsole );
    Subscription tool = input.claimKeyboardFocus( InputKeyboardFocus::Tool );
    SW_EXPECT_TRUE( input.getKeyboardFocus() == InputKeyboardFocus::Tool );
    console.reset(); // 도구 창이 덮은 동안 콘솔이 사라진다 — 도구가 놓을 때 콘솔로 돌아가면 게임이 키보드를 영영 받지 못한다
    SW_EXPECT_TRUE( input.getKeyboardFocus() == InputKeyboardFocus::Tool );
    tool.reset();
    SW_EXPECT_TRUE( input.getKeyboardFocus() == InputKeyboardFocus::UI );
    textField.reset();
    SW_EXPECT_TRUE( input.getKeyboardFocus() == InputKeyboardFocus::Game );
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [InputMouseLockTest] 새 조종자가 쥔 뒤 떠나는 조종자가 놓아도 잠금이 풀리지 않고, 마지막 쥔 것이 풀리면 커서가 돌아옵니다. */
SW_TEST_CASE( InputMouseLockTest, LeavingOwnerKeepsTheNewLock )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    Subscription leaving = input.claimMouseLock( WindowPointerLock::Locked );
    Subscription entered = input.claimMouseLock( WindowPointerLock::Locked );
    leaving.reset(); // 이전 씬의 조종자가 새 조종자의 빙의 뒤에 사라진다
    SW_EXPECT_TRUE( input.getMouse()->getLockMode() == WindowPointerLock::Locked );
    SW_EXPECT_FALSE( input.getMouse()->isCursorVisible() );
    entered.reset();
    SW_EXPECT_TRUE( input.getMouse()->getLockMode() == WindowPointerLock::Released );
    SW_EXPECT_TRUE( input.getMouse()->isCursorVisible() );
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
