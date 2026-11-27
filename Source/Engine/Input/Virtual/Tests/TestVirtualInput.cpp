// VirtualInputScriptTest · InputReplayTest: 가상 입력 원천: 프레임 순서 · 탭 · 마우스 위치 · 밀기, 녹화 · 시작 프레임 · 파일 왕복과 망가진 파일 거절, VirtualInputAttachmentTest: 붙임의 쌓임과 수명(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Virtual/InputReplay.h"
#include "Engine/Input/Virtual/VirtualInputScript.h"

using namespace sw;

namespace
{
    vector<RawInputEvent> emit( IVirtualInputSource& source, uint32 frameIndex )
    {
        vector<RawInputEvent> listEvent;
        source.emitFrame( frameIndex, listEvent );
        return listEvent;
    }

    /** @brief 파일 머리말(매직 4 + 버전 4 + 이름 길이 4 + 프레임 수 4)의 프레임 수를 고칩니다. */
    void writeFrameCount( vector<uint8>& inoutBytes, uint32 frameCount )
    {
        constexpr size_t kFrameCountOffset = 12;
        for ( size_t index = 0; index < sizeof( uint32 ); ++index )
        {
            inoutBytes[kFrameCountOffset + index] = static_cast<uint8>( frameCount >> ( index * 8 ) );
        }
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

/** @brief [VirtualInputScriptTest] 탭은 누르고 그 프레임 수 뒤에 뗀다. 만들 수 없는 슬롯은 거절하고 아무것도 더하지 않는다 */
SW_TEST_CASE( VirtualInputScriptTest, TapsAndBadSlots )
{
    VirtualInputScript script;
    SW_REQUIRE_TRUE( script.addTap( 1, InputSlot::fromKey( Key::A ), 2 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 1 ).size() );
    SW_EXPECT_TRUE( emit( script, 2 ).empty() );
    const vector<RawInputEvent> listUp = emit( script, 3 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listUp.size() );
    SW_EXPECT_TRUE( listUp[0]._type == RawInputEventKind::KeyUp );

    VirtualInputScript sameFrame;
    SW_REQUIRE_TRUE( sameFrame.addTap( 1, InputSlot::fromKey( Key::A ), 0 ) );
    SW_EXPECT_EQUAL( size_t( 2 ), emit( sameFrame, 1 ).size() );

    VirtualInputScript bad;
    SW_EXPECT_FALSE( bad.addSlot( 1, InputSlot{ InputDeviceKind::Keyboard, 0, static_cast<uint16>( Key::Count ) }, true ) );
    SW_EXPECT_FALSE( bad.addTap( 1, InputSlot{ InputDeviceKind::Mouse, 0, static_cast<uint16>( MouseButton::Count ) } ) );
    SW_EXPECT_FALSE( bad.addSlot( 1, InputSlot{ InputDeviceKind::Gamepad, 0, static_cast<uint16>( GamepadButton::Count ) }, true ) );
    SW_EXPECT_EQUAL( uint32( 0 ), bad.getEntryCount() );
}

/** @brief [VirtualInputScriptTest] 마우스 버튼은 그때까지의 마지막 위치에서 눌린다. 같은 프레임이면 먼저 더한 이동까지 본다 */
SW_TEST_CASE( VirtualInputScriptTest, MouseButtonUsesLastPosition )
{
    VirtualInputScript script;
    SW_REQUIRE_TRUE( script.addSlot( 0, InputSlot::fromMouseButton( MouseButton::Left ), true ) );
    script.addMousePosition( 3, 10, 20 );
    SW_REQUIRE_TRUE( script.addSlot( 3, InputSlot::fromMouseButton( MouseButton::Left ), false ) );
    script.addMousePosition( 9, 70, 80 );
    SW_REQUIRE_TRUE( script.addSlot( 5, InputSlot::fromMouseButton( MouseButton::Right ), true ) ); // 앞 프레임에 끼운다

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
    const InputSlot    keyW{ InputDeviceKind::Keyboard, 0, static_cast<uint16>( Key::W ) };
    SW_REQUIRE_TRUE( script.addTap( 1, keyW, 2 ) );
    SW_REQUIRE_TRUE( script.addTap( 5, keyW, 2 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 1 ).size() ); // 첫 탭의 누르기가 나갔다

    script.delayEventsFrom( 2, 1 ); // 프레임 2 · 3 에서 시계를 멈춘다
    script.delayEventsFrom( 3, 1 );
    SW_EXPECT_TRUE( emit( script, 2 ).empty() );
    const vector<RawInputEvent> listRelease = emit( script, 3 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRelease.size() ); // 떼기는 밀리지 않았다
    SW_EXPECT_TRUE( listRelease[0]._type == RawInputEventKind::KeyUp );
    SW_EXPECT_TRUE( emit( script, 5 ).empty() ); // 아직 나가지 않은 둘째 탭은 둘 다 밀렸다
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 7 ).size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), emit( script, 9 ).size() );
}

/** @brief [InputReplayTest] 녹화 중에만 프레임이 쌓이고, 재생은 프레임 번호로 그 이벤트를 낸다. 길이를 더하고 끝을 안다 */
SW_TEST_CASE( InputReplayTest, RecordsAndEmits )
{
    InputReplay                 replay;
    const vector<RawInputEvent> listEvent{ RawInputEvent::makeKeyDown( Key::A ) };
    replay.recordFrame( 0.5f, listEvent ); // 아직 녹화 전이다
    SW_EXPECT_EQUAL( uint32( 0 ), replay.getFrameCount() );

    replay.startRecording();
    SW_EXPECT_EQUAL( string( "NewReplay" ), replay.getReplayName() );
    SW_EXPECT_TRUE( replay.isRecording() );
    replay.recordFrame( 0.25f, listEvent );
    replay.recordFrame( 0.5f, {} );
    replay.stopRecording();
    replay.recordFrame( 0.5f, listEvent ); // 멈춘 뒤다

    SW_EXPECT_EQUAL( uint32( 2 ), replay.getFrameCount() );
    SW_EXPECT_NEAR( 0.75f, replay.getTotalDuration(), 1.0e-5f );
    SW_EXPECT_EQUAL( size_t( 1 ), emit( replay, 0 ).size() );
    SW_EXPECT_TRUE( emit( replay, 1 ).empty() );
    SW_EXPECT_TRUE( emit( replay, 2 ).empty() ); // 끝 뒤다
    SW_EXPECT_FALSE( replay.isFinished( 1 ) );
    SW_EXPECT_TRUE( replay.isFinished( 2 ) );

    replay.startRecording( "again" ); // 있던 프레임을 지운다
    SW_EXPECT_EQUAL( uint32( 0 ), replay.getFrameCount() );
}

/** @brief [InputReplayTest] 상한을 준 녹화는 그 프레임 수를 채운 순간 스스로 멈춘다(버그 리포트 세션 기록의 고정 용량). 다시 시작하면 상한도 새로 정한다 */
SW_TEST_CASE( InputReplayTest, FrameLimitStopsRecording )
{
    InputReplay replay;
    replay.startRecording( "capped", 2 );
    replay.recordFrame( 0.1f, {} );
    SW_EXPECT_TRUE( replay.isRecording() );
    replay.recordFrame( 0.1f, {} );
    SW_EXPECT_FALSE( replay.isRecording() );
    replay.recordFrame( 0.1f, {} ); // 상한 뒤다
    SW_EXPECT_EQUAL( uint32( 2 ), replay.getFrameCount() );

    replay.startRecording( "unlimited" );
    for ( uint32 frame = 0; frame < 5; ++frame )
    {
        replay.recordFrame( 0.1f, {} );
    }
    SW_EXPECT_TRUE( replay.isRecording() );
    SW_EXPECT_EQUAL( uint32( 5 ), replay.getFrameCount() );
}

/** @brief [InputReplayTest] 파일: 이름 · 시간 · 이벤트가 되돌아온다 */
SW_TEST_CASE( InputReplayTest, FileRoundTrips )
{
    const AbsolutePath path = test::makeScratchPath( "roundtrip.swreplay" );
    InputReplay        replay;
    replay.startRecording( "demo" );
    replay.recordFrame( 0.25f, { RawInputEvent::makeKeyDown( Key::A ), RawInputEvent::makeMouseMove( 3, 4 ) } );
    replay.recordFrame( 0.5f, {} );
    replay.stopRecording();
    SW_REQUIRE_TRUE( replay.saveToFile( path ) );

    InputReplay loaded;
    SW_REQUIRE_TRUE( loaded.loadFromFile( path ) );
    SW_EXPECT_EQUAL( string( "demo" ), loaded.getReplayName() );
    SW_REQUIRE_EQUAL( uint32( 2 ), loaded.getFrameCount() );
    SW_EXPECT_NEAR( 0.25f, loaded.getFrames()[0]._deltaTime, 1.0e-5f );
    SW_REQUIRE_EQUAL( size_t( 2 ), loaded.getFrames()[0]._listRawEvent.size() );
    SW_EXPECT_TRUE( loaded.getFrames()[0]._listRawEvent[0]._payload._keyData._key == Key::A );
    SW_EXPECT_EQUAL( 3, loaded.getFrames()[0]._listRawEvent[1]._payload._mouseData._x );
}

/**
 * @brief [InputReplayTest] 저장 → 읽기 → 저장이 같은 바이트다 - Input Map Editor 의 녹화 Save · Load 왕복(편집기 저장 왕복 시나리오의 녹화 몫)
 * @details 녹화 파일은 패널 상태가 없는 형식이라 시나리오가 아니라 여기서 본다. 읽기가 값을 잃거나 바꾸면 둘째 저장이 달라진다.
 */
SW_TEST_CASE( InputReplayTest, SaveLoadSaveKeepsBytes )
{
    const AbsolutePath firstPath  = test::makeScratchPath( "first.swreplay" );
    const AbsolutePath secondPath = test::makeScratchPath( "second.swreplay" );
    InputReplay        replay;
    replay.startRecording( "roundtrip" );
    replay.recordFrame( 0.016f, { RawInputEvent::makeKeyDown( Key::Space ), RawInputEvent::makeMouseMove( -7, 12 ) } );
    replay.recordFrame( 0.033f, {} );
    replay.recordFrame( 0.5f, { RawInputEvent::makeKeyDown( Key::A ) } );
    replay.stopRecording();
    SW_REQUIRE_TRUE( replay.saveToFile( firstPath ) );

    InputReplay loaded;
    SW_REQUIRE_TRUE( loaded.loadFromFile( firstPath ) );
    SW_REQUIRE_TRUE( loaded.saveToFile( secondPath ) );

    vector<uint8> firstBytes;
    vector<uint8> secondBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( firstPath, firstBytes ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readFile( secondPath, secondBytes ).has_value() );
    SW_EXPECT_TRUE( firstBytes.empty() == false );
    SW_EXPECT_TRUE( firstBytes == secondBytes );
}

/** @brief [InputReplayTest] 망가진 파일은 거절하고 있던 녹화를 지킨다 - 없는 파일 · 매직 · 버전 · 잘린 이름과 프레임 · 터무니없는 프레임 수(큰 할당을 하지 않는다) */
SW_TEST_CASE( InputReplayTest, BrokenFilesAreRefused )
{
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_LOG( "InputReplay.InputReplayTruncatedName" );
    SW_EXPECT_LOG( "InputReplay.InputReplayTruncatedFrame" );
    const AbsolutePath path = test::makeScratchPath( "broken.swreplay" );
    InputReplay        replay;
    replay.startRecording( "kept" );
    replay.recordFrame( 0.25f, { RawInputEvent::makeKeyDown( Key::A ) } );
    replay.stopRecording();
    SW_REQUIRE_TRUE( replay.saveToFile( path ) );
    vector<uint8> good;
    SW_REQUIRE_TRUE( FileUtil::readFile( path, good ).has_value() );

    const auto refuses = [&]( const vector<uint8>& bytes )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( path, bytes.data(), bytes.size() ).has_value() );
        SW_EXPECT_FALSE( replay.loadFromFile( path ) );
        SW_EXPECT_EQUAL( string( "kept" ), replay.getReplayName() );
        SW_EXPECT_EQUAL( uint32( 1 ), replay.getFrameCount() );
    };

    SW_EXPECT_FALSE( replay.loadFromFile( test::makeScratchPath( "nothing.swreplay" ) ) );
    refuses( vector<uint8>( good.begin(), good.begin() + 3 ) ); // 머리말이 없다

    vector<uint8> badMagic = good;
    badMagic[0]            = 'X';
    refuses( badMagic );

    vector<uint8> badVersion = good;
    badVersion[4]            = 0xEE;
    refuses( badVersion );

    refuses( vector<uint8>( good.begin(), good.begin() + 17 ) ); // 이름 중간에서 끝난다
    refuses( vector<uint8>( good.begin(), good.end() - 1 ) );    // 이벤트 중간에서 끝난다

    vector<uint8> hugeCount = good;
    writeFrameCount( hugeCount, 0xFFFFFFFFu );
    refuses( hugeCount );

    // 어느 길이로 잘려도 거절한다. 머리말 뒤의 이름 · 프레임 시간 · 이벤트 수는 형식이 정한 차례다.
    for ( size_t length = 1; length < good.size(); ++length )
    {
        refuses( vector<uint8>( good.begin(), good.begin() + static_cast<ptrdiff_t>( length ) ) );
    }

    // 머리말 16 바이트 · 이름 "kept" 뒤가 프레임 시간이고 그 뒤가 이벤트 수다.
    const uint32  nanBits   = 0x7FC00000u;
    const uint32  hugeEvent = 0xFFFFFFFFu;
    vector<uint8> nanDelta  = good;
    Memory::copy( nanDelta.data() + 20, &nanBits, sizeof( nanBits ) );
    refuses( nanDelta );
    vector<uint8> craftedEvents = good;
    Memory::copy( craftedEvents.data() + 24, &hugeEvent, sizeof( hugeEvent ) );
    refuses( craftedEvents );
}

/** @brief [VirtualInputAttachmentTest] 위에 붙은 원천이 떨어지면 아래 원천이 제 프레임 번호(멈춘 동안에도 흐른다)로 다시 낸다. 구독이 사라지면 떼어진다 */
SW_TEST_CASE( VirtualInputAttachmentTest, LowerSourceResumes )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( input.initialize() );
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
        SW_EXPECT_TRUE( input.getVirtualInput() == &upper );
        SW_EXPECT_TRUE( input.isOSInputSuppressed() ); // 아래의 배타는 위의 혼합이 풀지 않는다
        input.beginFrame( RealSeconds{ 0.016f } );
        SW_EXPECT_TRUE( input.getKeyboard()->isKeyDown( Key::C ) );
        SW_EXPECT_FALSE( input.getKeyboard()->isKeyDown( Key::A ) );
        input.endFrame();

        upperAttachment.reset();
        SW_EXPECT_TRUE( input.getVirtualInput() == &lower );
        SW_EXPECT_EQUAL( 2u, input.getVirtualFrameIndex( lower ) );
        input.beginFrame( RealSeconds{ 0.016f } );
        SW_EXPECT_TRUE( input.getKeyboard()->isKeyDown( Key::B ) );
        SW_EXPECT_FALSE( input.getKeyboard()->isKeyDown( Key::C ) ); // 떨어진 원천의 누름은 남지 않는다
        input.endFrame();
    }
    SW_EXPECT_FALSE( input.isVirtualInputAttached() );
    SW_EXPECT_FALSE( input.isOSInputSuppressed() );
    input.shutdown();
}

/** @brief [VirtualInputAttachmentTest] 아래 붙임이 풀리면 위 붙임도 떨어지고 그 구독은 무효가 된다(시나리오가 끝나면 그 시나리오가 부른 재생도 끝난다) */
SW_TEST_CASE( VirtualInputAttachmentTest, ReleasingLowerEndsUpper )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( input.initialize() );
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
    input.shutdown();
    SW_EXPECT_FALSE( again.isActive() );
}

/** @brief [VirtualInputAttachmentTest] 같은 원천을 두 번 붙이면 거절하고 먼저 붙임을 그대로 둔다 */
SW_TEST_CASE( VirtualInputAttachmentTest, SameSourceIsRefused )
{
    SW_EXPECT_LOG( "InputSubsystem.VirtualInputAlreadyAttached" );
    InputSubsystem input;
    SW_REQUIRE_TRUE( input.initialize() );
    VirtualInputScript script;
    const Subscription first  = input.attachVirtualInput( script );
    const Subscription second = input.attachVirtualInput( script );
    SW_EXPECT_TRUE( first.isActive() );
    SW_EXPECT_FALSE( second.isActive() );
    SW_EXPECT_TRUE( input.getVirtualInput() == &script );
    input.shutdown();
}

/** @brief [VirtualInputAttachmentTest] 탐색은 붙어 있는 원천을 떼지 않고 그 프레임 번호도 흘리지 않으며, 만든 장치 상태를 남긴다 */
SW_TEST_CASE( VirtualInputAttachmentTest, SeekKeepsOtherSource )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( input.initialize() );
    InputReplay replay;
    replay.startRecording();
    replay.recordFrame( 0.016f, { RawInputEvent::makeKeyDown( Key::A ) } );
    replay.recordFrame( 0.016f, {} );
    replay.stopRecording();
    VirtualInputScript script;
    const Subscription attachment = input.attachVirtualInput( script );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();

    replay.seekTo( input, 2 );
    SW_EXPECT_TRUE( input.getVirtualInput() == &script );
    SW_EXPECT_EQUAL( 1u, input.getVirtualFrameIndex( script ) );
    SW_EXPECT_TRUE( input.getKeyboard()->isKeyDown( Key::A ) );
    SW_EXPECT_EQUAL( 2u, replay.getStartFrameIndex() );
    input.shutdown();
}
