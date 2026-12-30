// VirtualInputScriptTest: 가상 입력 원천의 프레임 순서 · 탭 · 마우스 위치 · 밀기, VirtualInputAttachmentTest: 붙임의 쌓임과 수명(nogpu). 녹화 트랙은 Test/Unit/Engine/World/Replay 가 본다.
#include "pch.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestVirtualInput )

using namespace sw;

namespace
{
    vector<RawInputEvent> emit( IVirtualInputSource& source, uint32 frameIndex )
    {
        vector<RawInputEvent> listEvent;
        source.emitFrame( frameIndex, listEvent );
        return listEvent;
    }
} // namespace

/** @brief [VirtualInputScriptTest] 이벤트는 그 프레임에만 나오고, 같은 프레임은 더한 순서를 지킨다. 뒤늦게 앞 프레임에 더해도 순서가 맞다 */
SW_TEST_CASE( VirtualInputScriptTest, EmitsInFrameOrder )
{
    VirtualInputScript script;
    script.addEvent( 5, RawInputEvent::makeKeyDown( Key::A ) );
    script.addEvent( 5, RawInputEvent::makeKeyDown( Key::B ) );
    script.addEvent( 2, RawInputEvent::makeKeyDown( Key::C ) );
    SW_EXPECT_EQUAL( uint32( 3 ), script.getEntryCount() );

    SW_EXPECT_TRUE( emit( script, 0 ).empty() );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 2 ).size() );
    SW_EXPECT_TRUE( emit( script, 3 ).empty() );
    const vector<RawInputEvent> listEvent = emit( script, 5 );
    SW_REQUIRE_EQUAL( size_t( 2 ), listEvent.size() );
    SW_EXPECT_TRUE( listEvent[0]._payload._keyData._key == Key::A );
    SW_EXPECT_TRUE( listEvent[1]._payload._keyData._key == Key::B );

    SW_EXPECT_FALSE( script.isFinished( 5 ) );
    SW_EXPECT_TRUE( script.isFinished( 6 ) );

    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 2 ).size() ); // 되감아도 다시 나온다
    script.clear();
    SW_EXPECT_TRUE( script.isFinished( 0 ) );
}

/**
 * @brief [VirtualInputScriptTest] 뗌 없는 누름 · 0 으로 돌리지 않은 축은 끝까지 쥔 채 남고, 탭 · 눌렀다 뗀 키 · 0 으로 돌린 축은 남지 않는다
 * @details 변이: 종류만 보고 "누름이 있다" 로 답하면 탭뿐인 시나리오가 배속을 받지 못하고, 뗌을 다른 컨트롤과 섞어 보면 쥔 채 끝나는 시나리오가 배속을 받는다.
 */
SW_TEST_CASE( VirtualInputScriptTest, ReportsControlsLeftHeldAtEnd )
{
    VirtualInputScript released;
    SW_EXPECT_FALSE( released.hasHeldControlAtEnd() ); // 빈 원천
    SW_REQUIRE_TRUE( released.addTap( 1, InputKey::fromKey( Key::A ), 2 ) );
    SW_REQUIRE_TRUE( released.addSlot( 4, InputKey::fromKey( Key::W ), true ) );
    SW_REQUIRE_TRUE( released.addSlot( 9, InputKey::fromKey( Key::W ), false ) );
    released.addGamepadAxisHold( 2, 5, RawInputEvent::kLeftStickAxisX, 1.0f );
    released.addMouseDelta( 3, 4.0f, 0.0f ); // 순간 이벤트
    SW_EXPECT_FALSE( released.hasHeldControlAtEnd() );

    VirtualInputScript heldKey;
    SW_REQUIRE_TRUE( heldKey.addSlot( 4, InputKey::fromKey( Key::W ), true ) );
    SW_REQUIRE_TRUE( heldKey.addSlot( 6, InputKey::fromKey( Key::A ), false ) ); // 다른 키의 뗌은 W 를 놓지 않는다
    SW_EXPECT_TRUE( heldKey.hasHeldControlAtEnd() );

    VirtualInputScript heldAxis;
    heldAxis.addGamepadAxis( 1, RawInputEvent::kLeftStickAxisX, 0.5f );
    SW_EXPECT_TRUE( heldAxis.hasHeldControlAtEnd() );
    heldAxis.addGamepadAxis( 7, RawInputEvent::kLeftStickAxisX, 0.0f );
    SW_EXPECT_FALSE( heldAxis.hasHeldControlAtEnd() );
}

/** @brief [VirtualInputScriptTest] 새로 시작하는 누름 · 축만 시작으로 센다. 뗌 · 순간 이벤트 · 이미 시작한 되풀이 탭의 남은 누름은 세지 않고, 밀면 시작도 따라간다 */
SW_TEST_CASE( VirtualInputScriptTest, ReportsControlsStartingAtFrame )
{
    VirtualInputScript script;
    SW_REQUIRE_TRUE( script.addRepeatedTap( 1, InputKey::fromKey( Key::W ), 1, 2, 3 ) ); // 누름 1 · 4
    SW_REQUIRE_TRUE( script.addTap( 6, InputKey::fromKey( Key::A ), 2 ) );
    script.addMousePosition( 7, 10, 20 );
    script.addGamepadAxisHold( 9, 2, RawInputEvent::kLeftStickAxisX, 1.0f );

    SW_EXPECT_FALSE( script.hasControlStartingAt( 0 ) );
    SW_EXPECT_TRUE( script.hasControlStartingAt( 1 ) );
    SW_EXPECT_FALSE( script.hasControlStartingAt( 2 ) ); // 뗌
    SW_EXPECT_FALSE( script.hasControlStartingAt( 4 ) ); // 되풀이 탭의 둘째 누름은 밀리지 않는다
    SW_EXPECT_TRUE( script.hasControlStartingAt( 6 ) );
    SW_EXPECT_FALSE( script.hasControlStartingAt( 7 ) ); // 커서 이동
    SW_EXPECT_FALSE( script.hasControlStartingAt( 8 ) );
    SW_EXPECT_TRUE( script.hasControlStartingAt( 9 ) );
    SW_EXPECT_FALSE( script.hasControlStartingAt( 11 ) ); // 축 되돌림

    script.delayEventsFrom( 6, 1 );
    SW_EXPECT_FALSE( script.hasControlStartingAt( 6 ) );
    SW_EXPECT_TRUE( script.hasControlStartingAt( 7 ) );
}

/** @brief [VirtualInputScriptTest] 탭은 누르고 그 프레임 수 뒤에 뗀다. 만들 수 없는 슬롯은 거절하고 아무것도 더하지 않는다 */
SW_TEST_CASE( VirtualInputScriptTest, TapsAndBadSlots )
{
    VirtualInputScript script;
    SW_REQUIRE_TRUE( script.addTap( 1, InputKey::fromKey( Key::A ), 2 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 1 ).size() );
    SW_EXPECT_TRUE( emit( script, 2 ).empty() );
    const vector<RawInputEvent> listUp = emit( script, 3 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listUp.size() );
    SW_EXPECT_TRUE( listUp[0]._type == RawInputEventType::KeyUp );

    VirtualInputScript sameFrame;
    SW_REQUIRE_TRUE( sameFrame.addTap( 1, InputKey::fromKey( Key::A ), 0 ) );
    SW_EXPECT_EQUAL( size_t( 2 ), emit( sameFrame, 1 ).size() );

    VirtualInputScript bad;
    SW_EXPECT_FALSE( bad.addSlot( 1, InputKey{ InputDeviceType::Keyboard, 0, static_cast<uint16>( Key::Count ) }, true ) );
    SW_EXPECT_FALSE( bad.addTap( 1, InputKey{ InputDeviceType::Mouse, 0, static_cast<uint16>( MouseButton::Count ) } ) );
    SW_EXPECT_FALSE( bad.addSlot( 1, InputKey{ InputDeviceType::Gamepad, 0, static_cast<uint16>( GamepadButton::Count ) }, true ) );
    SW_EXPECT_EQUAL( uint32( 0 ), bad.getEntryCount() );
}

/** @brief [VirtualInputScriptTest] 마우스 버튼은 그때까지의 마지막 위치에서 눌린다. 같은 프레임이면 먼저 더한 이동까지 본다 */
SW_TEST_CASE( VirtualInputScriptTest, MouseButtonUsesLastPosition )
{
    VirtualInputScript script;
    SW_REQUIRE_TRUE( script.addSlot( 0, InputKey::fromMouseButton( MouseButton::Left ), true ) );
    script.addMousePosition( 3, 10, 20 );
    SW_REQUIRE_TRUE( script.addSlot( 3, InputKey::fromMouseButton( MouseButton::Left ), false ) );
    script.addMousePosition( 9, 70, 80 );
    SW_REQUIRE_TRUE( script.addSlot( 5, InputKey::fromMouseButton( MouseButton::Right ), true ) ); // 앞 프레임에 끼운다

    const vector<RawInputEvent> listFirst = emit( script, 0 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_EXPECT_EQUAL( 0, listFirst[0]._payload._mouseData._x );

    const vector<RawInputEvent> listThird = emit( script, 3 );
    SW_REQUIRE_EQUAL( size_t( 2 ), listThird.size() );
    SW_EXPECT_EQUAL( 10, listThird[1]._payload._mouseData._x );
    SW_EXPECT_EQUAL( 20, listThird[1]._payload._mouseData._y );

    const vector<RawInputEvent> listFifth = emit( script, 5 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFifth.size() );
    SW_EXPECT_EQUAL( 10, listFifth[0]._payload._mouseData._x ); // 프레임 9 의 이동은 아직이다
}

/** @brief [VirtualInputScriptTest] 밀기: 그 프레임 이후만 뒤로 간다. 이미 낸 이벤트는 다시 나오지 않는다 */
SW_TEST_CASE( VirtualInputScriptTest, DelayMovesOnlyLaterEvents )
{
    VirtualInputScript script;
    script.addEvent( 1, RawInputEvent::makeKeyDown( Key::A ) );
    script.addEvent( 4, RawInputEvent::makeKeyDown( Key::B ) );
    script.addEvent( 6, RawInputEvent::makeKeyDown( Key::C ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 1 ).size() );

    script.delayEventsFrom( 2, 10 );
    SW_EXPECT_TRUE( emit( script, 4 ).empty() );
    SW_EXPECT_TRUE( emit( script, 6 ).empty() );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 14 ).size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 16 ).size() );
    SW_EXPECT_TRUE( script.isFinished( 17 ) );
}

/** @brief [VirtualInputScriptTest] 밀기: 누르기가 이미 나간 탭의 떼기는 제 프레임에 난다 — 조건 대기가 시계를 멈춰도 키가 눌린 채로 남지 않는다 */
SW_TEST_CASE( VirtualInputScriptTest, DelayKeepsReleaseOfEmittedTap )
{
    VirtualInputScript script;
    const InputKey     keyW{ InputDeviceType::Keyboard, 0, static_cast<uint16>( Key::W ) };
    SW_REQUIRE_TRUE( script.addTap( 1, keyW, 2 ) );
    SW_REQUIRE_TRUE( script.addTap( 5, keyW, 2 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 1 ).size() ); // 첫 탭의 누르기가 나갔다

    script.delayEventsFrom( 2, 1 ); // 프레임 2 · 3 에서 시계를 멈춘다
    script.delayEventsFrom( 3, 1 );
    SW_EXPECT_TRUE( emit( script, 2 ).empty() );
    const vector<RawInputEvent> listRelease = emit( script, 3 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRelease.size() ); // 떼기는 밀리지 않았다
    SW_EXPECT_TRUE( listRelease[0]._type == RawInputEventType::KeyUp );
    SW_EXPECT_TRUE( emit( script, 5 ).empty() ); // 아직 나가지 않은 둘째 탭은 둘 다 밀렸다
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 7 ).size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 9 ).size() );
}

/** @brief [VirtualInputScriptTest] 밀기: 이미 시작한 되풀이 탭의 남은 누름은 제 프레임에 난다 — 누른 수를 기다리는 조건 대기가 선다(`<Action count>` 뒤의 대기) */
SW_TEST_CASE( VirtualInputScriptTest, DelayKeepsStartedRepeatedTap )
{
    VirtualInputScript script;
    const InputKey     keyW{ InputDeviceType::Keyboard, 0, static_cast<uint16>( Key::W ) };
    SW_REQUIRE_TRUE( script.addRepeatedTap( 1, keyW, 1, 3, 3 ) );
    SW_REQUIRE_TRUE( script.addTap( 2, InputKey{ InputDeviceType::Keyboard, 0, static_cast<uint16>( Key::A ) }, 1 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 1 ).size() );
    for ( uint32 frame = 2; frame <= 8; ++frame )
    {
        script.delayEventsFrom( frame, 1 ); // 조건 대기 내내 시계가 멈춘다
        const bool bQuiet = frame == 3 || frame == 6;
        SW_EXPECT_EQUAL( bQuiet ? size_t( 0 ) : size_t( 1 ), emit( script, frame ).size() );
    }
    SW_EXPECT_EQUAL( size_t( 1 ), emit( script, 9 ).size() ); // 뒤 단계의 A 는 대기만큼 밀렸다
    SW_EXPECT_EQUAL( size_t( 1 ), emit( script, 10 ).size() );

    // 아직 시작하지 않은 되풀이 탭은 통째로 밀린다
    VirtualInputScript later;
    SW_REQUIRE_TRUE( later.addRepeatedTap( 4, keyW, 1, 2, 2 ) );
    later.delayEventsFrom( 2, 10 );
    SW_EXPECT_TRUE( emit( later, 4 ).empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( later, 14 ).size() );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( later, 16 ).size() );
}

/** @brief [VirtualInputScriptTest] 같은 키의 구간이 겹치면 마지막 구간의 끝에서만 뗀다 — 앞 단계의 떼기가 다음 단계의 누름을 끊지 않는다. 겹친 채 시작하면 떼고 다음 프레임에 누르고, 맞닿은 구간은 한 프레임에 떼고 누른다 */
SW_TEST_CASE( VirtualInputScriptTest, OverlappingSpansReleaseOnce )
{
    const InputKey     keyD{ InputDeviceType::Keyboard, 0, static_cast<uint16>( Key::D ) };
    const InputKey     keyA{ InputDeviceType::Keyboard, 0, static_cast<uint16>( Key::A ) };
    VirtualInputScript script;
    SW_REQUIRE_TRUE( script.addTap( 1, keyD, 6 ) );
    SW_REQUIRE_TRUE( script.addTap( 2, keyA, 3 ) ); // 다른 키는 상관없다
    SW_REQUIRE_TRUE( script.addTap( 3, keyD, 10 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 1 ).size() );
    script.delayEventsFrom( 2, 1 ); // 조건 대기 한 프레임: 뒤 구간은 4 ~ 14 가 되고 앞 구간의 끝은 7 에 남는다
    const vector<RawInputEvent> listRelease = emit( script, 4 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRelease.size() ); // 앞 구간이 쥔 채라 먼저 뗀다 — 쥔 채로 두면 새 누름이 게임에 닿지 않는다
    SW_EXPECT_TRUE( listRelease[0]._type == RawInputEventType::KeyUp );
    const vector<RawInputEvent> listDelayedPress = emit( script, 5 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listDelayedPress.size() );
    SW_EXPECT_TRUE( listDelayedPress[0]._type == RawInputEventType::KeyDown );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( script, 6 ).size() ); // A 떼기
    SW_EXPECT_TRUE( emit( script, 7 ).empty() );
    const vector<RawInputEvent> listEndRelease = emit( script, 14 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listEndRelease.size() );
    SW_EXPECT_TRUE( listEndRelease[0]._type == RawInputEventType::KeyUp );

    VirtualInputScript axis;
    axis.addGamepadAxisHold( 1, 5, 0, 1.0f );
    axis.addGamepadAxisHold( 3, 5, 0, -1.0f );
    axis.addGamepadAxisHold( 3, 1, 1, 1.0f );
    const vector<RawInputEvent> listCentered = emit( axis, 3 );
    SW_REQUIRE_EQUAL( size_t( 2 ), listCentered.size() ); // 앞 구간을 되돌리고, 다른 축은 바로 기운다
    SW_EXPECT_NEAR( 0.0f, listCentered[0]._payload._gamepadData._axisValue, 1e-6f );
    const vector<RawInputEvent> listTilted = emit( axis, 4 );
    SW_REQUIRE_EQUAL( size_t( 2 ), listTilted.size() ); // 다시 기울이기 · 다른 축의 되돌림
    SW_EXPECT_NEAR( -1.0f, listTilted[0]._payload._gamepadData._axisValue, 1e-6f );
    SW_EXPECT_TRUE( emit( axis, 6 ).empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( axis, 8 ).size() );

    // 긴 누름 안의 짧은 탭은 한 프레임에 떼고 누르며, 긴 누름은 제 끝까지 쥔다.
    VirtualInputScript nested;
    SW_REQUIRE_TRUE( nested.addTap( 1, keyD, 9 ) );
    SW_REQUIRE_TRUE( nested.addTap( 4, keyD, 1 ) );
    const vector<RawInputEvent> listNested = emit( nested, 4 );
    SW_REQUIRE_EQUAL( size_t( 2 ), listNested.size() );
    SW_EXPECT_TRUE( listNested[0]._type == RawInputEventType::KeyUp );
    SW_EXPECT_TRUE( listNested[1]._type == RawInputEventType::KeyDown );
    SW_EXPECT_TRUE( emit( nested, 5 ).empty() );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( nested, 10 ).size() );

    // 겹쳐 있던 누르기가 밀려 앞 구간의 끝과 같은 프레임에 닿으면 떼기가 먼저 난다.
    VirtualInputScript touching;
    SW_REQUIRE_TRUE( touching.addTap( 1, keyD, 3 ) );
    SW_REQUIRE_TRUE( touching.addTap( 3, keyD, 3 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( touching, 1 ).size() );
    touching.delayEventsFrom( 2, 1 );
    const vector<RawInputEvent> listTouching = emit( touching, 4 );
    SW_REQUIRE_EQUAL( size_t( 2 ), listTouching.size() );
    SW_EXPECT_TRUE( listTouching[0]._type == RawInputEventType::KeyUp );
    SW_EXPECT_TRUE( listTouching[1]._type == RawInputEventType::KeyDown );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( touching, 7 ).size() );
}

/** @brief [VirtualInputAttachmentTest] 위에 붙은 원천이 떨어지면 아래 원천이 제 프레임 번호(멈춘 동안에도 흐른다)로 다시 낸다. 구독이 사라지면 떼어진다 */
SW_TEST_CASE( VirtualInputAttachmentTest, LowerSourceResumes )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    VirtualInputScript lower;
    lower.addEvent( 1, RawInputEvent::makeKeyDown( Key::A ) ); // 덮여 있는 동안의 이벤트는 내지 않는다
    lower.addEvent( 2, RawInputEvent::makeKeyDown( Key::B ) );
    VirtualInputScript upper;
    upper.addEvent( 0, RawInputEvent::makeKeyDown( Key::C ) );
    {
        const Subscription lowerAttachment = input.attachVirtualInput( lower );
        input.beginFrame( RealSeconds{ 0.016f } );
        input.endFrame();
        Subscription upperAttachment = input.attachVirtualInput( upper, VirtualInputMode::Mixed );
        SW_EXPECT_TRUE( input.findTopVirtualInput() == &upper );
        SW_EXPECT_TRUE( input.isOSInputSuppressed() ); // 아래의 배타는 위의 혼합이 풀지 않는다
        input.beginFrame( RealSeconds{ 0.016f } );
        SW_EXPECT_TRUE( input.getKeyboard()->isKeyDown( Key::C ) );
        SW_EXPECT_FALSE( input.getKeyboard()->isKeyDown( Key::A ) );
        input.endFrame();

        upperAttachment.reset();
        SW_EXPECT_TRUE( input.findTopVirtualInput() == &lower );
        SW_EXPECT_EQUAL( 2u, input.getVirtualFrameIndex( lower ) );
        input.beginFrame( RealSeconds{ 0.016f } );
        SW_EXPECT_TRUE( input.getKeyboard()->isKeyDown( Key::B ) );
        SW_EXPECT_FALSE( input.getKeyboard()->isKeyDown( Key::C ) ); // 떨어진 원천의 누름은 남지 않는다
        input.endFrame();
    }
    SW_EXPECT_FALSE( input.isVirtualInputAttached() );
    SW_EXPECT_FALSE( input.isOSInputSuppressed() );
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [VirtualInputAttachmentTest] 아래 붙임이 풀리면 위 붙임도 떨어지고 그 구독은 무효가 된다(시나리오가 끝나면 그 시나리오가 부른 재생도 끝난다) */
SW_TEST_CASE( VirtualInputAttachmentTest, ReleasingLowerEndsUpper )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    VirtualInputScript lower;
    VirtualInputScript upper;
    Subscription       lowerAttachment = input.attachVirtualInput( lower );
    input.setOSDeviceInputBlocked( true );
    Subscription upperAttachment = input.attachVirtualInput( upper );
    SW_EXPECT_TRUE( input.isOSDeviceInputBlocked() ); // 무인 실행은 재생이 덮어도 사람의 장치를 버린다

    lowerAttachment.reset();
    SW_EXPECT_FALSE( input.isVirtualInputAttached() );
    SW_EXPECT_FALSE( input.isOSDeviceInputBlocked() );
    SW_EXPECT_FALSE( upperAttachment.isActive() );

    const Subscription again = input.attachVirtualInput( upper );
    upperAttachment.reset(); // 무효가 된 옛 구독은 새 붙임을 떼지 않는다
    SW_EXPECT_TRUE( input.isVirtualInputAttached( upper ) );
    InputSubsystemTestAccess::shutdown( input );
    SW_EXPECT_FALSE( again.isActive() );
}

/** @brief [VirtualInputAttachmentTest] 같은 원천을 두 번 붙이면 거절하고 먼저 붙임을 그대로 둔다 */
SW_TEST_CASE( VirtualInputAttachmentTest, SameSourceIsRefused )
{
    SW_EXPECT_LOG( "InputSubsystem.VirtualInputAlreadyAttached" );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    VirtualInputScript script;
    const Subscription first  = input.attachVirtualInput( script );
    const Subscription second = input.attachVirtualInput( script );
    SW_EXPECT_TRUE( first.isActive() );
    SW_EXPECT_FALSE( second.isActive() );
    SW_EXPECT_TRUE( input.findTopVirtualInput() == &script );
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
