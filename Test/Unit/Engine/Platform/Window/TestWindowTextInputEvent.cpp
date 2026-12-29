#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Core/InputKeyTable.h"
#include "Engine/Platform/Window/AndroidInputConnectionState.h"
#include "Engine/Platform/Window/CallbackInputWindow.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/NativeWindowEvent.h"
#include "Engine/Platform/Window/PlatformInputEvent.h"
#include "Engine/Platform/Window/WindowTextInputEvent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/Platform/Window/FakeWindow.h"

SW_TEST_FILE_BEGIN( TestWindowTextInputEvent )

// WindowTextInputTest - 플랫폼 공통 입력기의 조합 → 확정 흐름(nogpu). 실제 입력기는 무인 환경(Xvfb)에 없어 가짜 창이 입력기의 몫을 스크립트로 낸다.
// 실제 XIM · text-input-v3 호출과 한글 입력 자체는 이 테스트가 보지 못한다.

using namespace sw;

namespace
{
    /** @brief 입력기 프로토콜을 흉내 내는 창입니다. 켜고 끄기 · 자리를 세고, 조합 · 확정을 실제 창과 같은 함수로 낸다. */
    class FakeInputMethodWindow final : public FakeWindow
    {
    public:
        uint32 _wantedChangeCount;
        uint32 _areaChangeCount;

        FakeInputMethodWindow()
            : FakeWindow{ NativeSurfaceType::Wayland }
            , _wantedChangeCount{ 0 }
            , _areaChangeCount{ 0 }
        {
        }

        /** @brief X11 XIM 의 PreeditDraw 처럼 일부를 고쳐 알립니다. */
        void imeEdit( uint32 first, uint32 deleteCount, string_view inserted )
        {
            _composition.applyEdit( first, deleteCount, inserted );
            dispatchTextInput( WindowTextInputType::Composition, _composition.getText() );
        }
        void imeCommit( string_view text )
        {
            dispatchTextInput( WindowTextInputType::Commit, text );
            _composition.clear();
            dispatchTextInput( WindowTextInputType::Composition, string_view{} );
        }

    protected:
        void applyTextInputWanted( bool /*bWanted*/ ) override { ++_wantedChangeCount; }
        void applyTextInputArea( const WindowTextInputArea& /*area*/ ) override { ++_areaChangeCount; }

    private:
        WindowTextComposition _composition;
    };

    /** @brief Android 창의 글 길만 있는 콜백 창입니다 — 입력 연결(`InputConnection`) 호출을 테스트가 내고, 옮기기 · 모으기 · 넘기기는 실제 코드다. */
    class FakeAndroidTextWindow final : public CallbackInputWindow
    {
    public:
        AndroidInputConnectionState _connection;

        bool                  initializeWindow( const utf8* /*pTitle*/, uint32 /*width*/, uint32 /*height*/ ) override { return true; }
        void                  destroy() override {}
        NativeSurfaceType     getSurfaceType() const override { return NativeSurfaceType::WebCanvas; }
        bool                  supportsPointerLock() const override { return false; }
        bool                  setPointerLock( WindowPointerLock lock ) override { return lock == WindowPointerLock::Released; }
        bool                  supportsCursorShape() const override { return false; }
        bool                  setCursorShape( CursorShape /*shape*/ ) override { return false; }
        bool                  setCursorVisible( bool /*bVisible*/ ) override { return false; }
        WindowFileDropSupport getFileDropSupport() const override { return WindowFileDropSupport::None; }
        using CallbackInputWindow::mapTouchSlot; // 손가락 칸 테스트(`WindowTouchSlotTest`)가 웹 · Android 창 없이 같은 길을 본다

        /** @brief 입력 연결 호출 하나(@p call 이 동작을 쌓는다)를 창에 모읍니다. */
        template <typename TCall>
        void callConnection( TCall&& call )
        {
            vector<AndroidTextAction> listAction;
            call( _connection, listAction );
            queueTextActions( listAction );
        }

    protected:
        void* getNativeHandle() const override { return nullptr; }
        void  applyTextInputWanted( bool /*bWanted*/ ) override {}
        void  applyTextInputArea( const WindowTextInputArea& /*area*/ ) override {}
        void  applyMotionSensorWanted( bool /*bWanted*/ ) override {}
    };

    /** @brief 창 → 입력 관리자 → 글 콜백을 잇고 받은 글을 적어 둡니다. 실제 경로의 `App::onWindowMessage` · `processNativeEvent` 자리입니다. */
    struct WindowTextInputTestUtil
    {
        InputSubsystem* _pInput{ nullptr };
        vector<string>  _listComposition;
        string          _committed;
        uint32          _commitCount{ 0 };
        vector<Key>     _listKeyDown; ///< 콜백 창이 낸 키(Android 키 번호를 실제 키 표로 옮긴 것)

        bool onWindowMessage( const NativeWindowEvent& event )
        {
            if ( event._message == NativeWindowEvent::kMessagePlatformInput )
            {
                const PlatformInputEvent& input = *reinterpret_cast<const PlatformInputEvent*>( event._lParam );
                if ( input._type == PlatformInputType::KeyDown )
                    _listKeyDown.push_back( InputKeyTable::mapAndroidKeyCode( input._keyCode ) );
            }
            if ( event._message == NativeWindowEvent::kMessageTextInput )
                _pInput->postWindowTextInput( *reinterpret_cast<const WindowTextInputEvent*>( event._lParam ) );
            return false;
        }
        void onComposition( string_view text ) { _listComposition.emplace_back( text ); }
        void onCommit( string_view text )
        {
            _committed += text;
            ++_commitCount;
        }
    };
} // namespace

/**
 * @brief [WindowTextInputTest] 조합 글의 일부 고침(글자 단위)을 글 전체로 바꾼다. 범위를 넘는 값은 끝에서 멈춘다
 */
SW_TEST_CASE( WindowTextInputTest, CompositionEditIsCharacterBased )
{
    WindowTextComposition composition;
    composition.applyEdit( 0, 0, "\xE3\x85\x8E" ); // ㅎ
    SW_EXPECT_TRUE( composition.getText() == "\xE3\x85\x8E" );
    composition.applyEdit( 0, 1, "\xED\x95\x98" ); // 하 - 한 글자(3 바이트)를 바꾼다
    SW_EXPECT_TRUE( composition.getText() == "\xED\x95\x98" );
    composition.applyEdit( 1, 0, "A" ); // 끝에 덧붙인다
    composition.applyEdit( 0, 1, string_view{} );
    SW_EXPECT_TRUE( composition.getText() == "A" );
    composition.applyEdit( 9, 9, "B" ); // 범위 밖
    SW_EXPECT_TRUE( composition.getText() == "AB" );
    composition.applyEdit( 1, 9, string_view{} );
    SW_EXPECT_TRUE( composition.getText() == "A" );
    composition.clear();
    SW_EXPECT_TRUE( composition.isEmpty() );
}

/**
 * @brief [WindowTextInputTest] `done` 이 묶음을 적용한다 - 확정 글이 나오고, 다음 묶음에 실리지 않은 조합은 빈 글이 된다(text-input-v3)
 */
SW_TEST_CASE( WindowTextInputTest, FrameAppliesOnDone )
{
    WindowTextInputFrame frame;
    string               commit;
    string               preedit;

    frame.setPendingPreedit( "ko" );
    SW_EXPECT_TRUE( frame.finish( commit, preedit ) );
    SW_EXPECT_TRUE( commit.empty() );
    SW_EXPECT_TRUE( preedit == "ko" );

    frame.setPendingPreedit( "ko" ); // 같은 조합
    SW_EXPECT_FALSE( frame.finish( commit, preedit ) );

    frame.setPendingCommit( "kor" ); // 조합 없는 묶음이다 - 확정되며 조합이 지워진다
    SW_EXPECT_TRUE( frame.finish( commit, preedit ) );
    SW_EXPECT_TRUE( commit == "kor" );
    SW_EXPECT_TRUE( preedit.empty() );

    SW_EXPECT_FALSE( frame.finish( commit, preedit ) );
    SW_EXPECT_TRUE( commit.empty() );

    frame.setPendingPreedit( "x" );
    (void)frame.finish( commit, preedit );
    SW_EXPECT_TRUE( frame.reset() ); // 포커스를 잃었다
    SW_EXPECT_FALSE( frame.reset() );
}

/**
 * @brief [WindowTextInputTest] 원하는 쪽이 하나라도 있으면 켜져 있다. 한쪽이 꺼도 다른 쪽을 끄지 않고, 값이 바뀔 때만 플랫폼에 내려간다. 자리도 같으면 내려가지 않는다
 */
SW_TEST_CASE( WindowTextInputTest, ClientsShareTheInputMethod )
{
    FakeInputMethodWindow window;
    SW_EXPECT_FALSE( window.isTextInputWanted() );

    window.requestTextInput( WindowTextInputClient::Engine, true );
    window.requestTextInput( WindowTextInputClient::Editor, true );
    SW_EXPECT_TRUE( window.isTextInputWanted() );
    SW_EXPECT_EQUAL( uint32{ 1 }, window._wantedChangeCount );

    window.requestTextInput( WindowTextInputClient::Engine, false );
    SW_EXPECT_TRUE( window.isTextInputWanted() );
    SW_EXPECT_EQUAL( uint32{ 1 }, window._wantedChangeCount );

    window.requestTextInput( WindowTextInputClient::Editor, false );
    SW_EXPECT_FALSE( window.isTextInputWanted() );
    SW_EXPECT_EQUAL( uint32{ 2 }, window._wantedChangeCount );

    WindowTextInputArea area;
    area._position   = int2{ 10, 20 };
    area._lineHeight = 16;
    window.setTextInputArea( area );
    window.setTextInputArea( area );
    SW_EXPECT_EQUAL( uint32{ 1 }, window._areaChangeCount );
}

/**
 * @brief [WindowTextInputTest] 조합 → 확정이 창에서 입력 관리자의 글 콜백까지 간다. 키보드 포커스 주인이 받고, 조합이 끝나면 빈 조합이 온다(막으면 위젯에 지운 글이 남는다)
 */
SW_TEST_CASE( WindowTextInputTest, CompositionThenCommitReachesTheFocusOwner )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    WindowTextInputTestUtil util;
    util._pInput = &input;

    FakeInputMethodWindow window;
    const Subscription    windowSubscription = window.registerCustomMessageHandler( SW_DELEGATE_METHOD( WindowMessageHandlerDelegate, &WindowTextInputTestUtil::onWindowMessage, &util ) );
    const Subscription    compositionSubscription =
        input.registerTextCompositionCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &WindowTextInputTestUtil::onComposition, &util ), InputKeyboardFocus::UI );
    const Subscription commitSubscription = input.registerTextInputCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &WindowTextInputTestUtil::onCommit, &util ), InputKeyboardFocus::UI );
    Subscription       keyboardFocus      = input.claimKeyboardFocus( InputKeyboardFocus::UI );

    window.imeEdit( 0, 0, "\xE3\x85\x8E" ); // ㅎ
    window.imeEdit( 0, 1, "\xED\x95\x98" ); // 하
    window.imeEdit( 0, 1, "\xED\x95\x9C" ); // 한
    window.imeCommit( "\xED\x95\x9C" );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();

    SW_REQUIRE_EQUAL( size_t{ 4 }, util._listComposition.size() );
    SW_EXPECT_TRUE( util._listComposition[0] == "\xE3\x85\x8E" );
    SW_EXPECT_TRUE( util._listComposition[2] == "\xED\x95\x9C" );
    SW_EXPECT_TRUE( util._listComposition[3].empty() );
    SW_EXPECT_TRUE( util._committed == "\xED\x95\x9C" );

    // 포커스가 게임이면 UI 콜백은 받지 않는다.
    keyboardFocus.reset();
    window.imeCommit( "x" );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();
    SW_EXPECT_TRUE( util._committed == "\xED\x95\x9C" );

    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [WindowTextInputTest] 글 이벤트 칸보다 긴 확정 글은 글자 경계에서 나뉘어 잃는 글자 없이 온다(입력기는 문장을 한 번에 확정한다)
 */
SW_TEST_CASE( WindowTextInputTest, LongCommitIsSplitOnCharacterBoundaries )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    WindowTextInputTestUtil util;
    util._pInput                          = &input;
    const Subscription commitSubscription = input.registerTextInputCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &WindowTextInputTestUtil::onCommit, &util ), InputKeyboardFocus::Game );

    string longText;
    for ( int32 index = 0; index < 40; ++index )
    {
        longText += "\xED\x95\x9C"; // 3 바이트 글자 40 개 - 120 바이트
    }
    WindowTextInputEvent event;
    event._type = WindowTextInputType::Commit;
    event._text = longText;
    input.postWindowTextInput( event );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();

    SW_EXPECT_TRUE( util._committed == longText );
    SW_EXPECT_TRUE( util._commitCount > 1 );

    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [WindowTextInputTest] 글 이벤트 칸보다 긴 조합 글도 잘리지 않고 콜백 한 번에 온전히 온다(일본어 긴 변환) - 빈 조합(취소)도 그대로 온다
 */
SW_TEST_CASE( WindowTextInputTest, LongCompositionArrivesWholeOnce )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    WindowTextInputTestUtil util;
    util._pInput = &input;
    const Subscription compositionSubscription =
        input.registerTextCompositionCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &WindowTextInputTestUtil::onComposition, &util ), InputKeyboardFocus::Game );

    string longText;
    for ( int32 index = 0; index < 40; ++index )
    {
        longText += "\xE3\x81\x82"; // あ - 3 바이트 글자 40 개, 120 바이트
    }
    WindowTextInputEvent event;
    event._type = WindowTextInputType::Composition;
    event._text = longText;
    input.postWindowTextInput( event );
    InputSubsystemTestAccess::postTextComposition( input, string_view{} );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();

    SW_REQUIRE_EQUAL( size_t{ 2 }, util._listComposition.size() );
    SW_EXPECT_TRUE( util._listComposition[0] == longText );
    SW_EXPECT_TRUE( util._listComposition[1].empty() );

    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [WindowTextInputTest] Android 입력 연결의 한글 조합 → 확정 → 지우기가 창에서 입력 관리자의 글 콜백과 키까지 간다(감사 P-4).
 *        조합은 확정 글에 들지 않고, 확정 뒤 빈 조합이 오며, 지우기는 백스페이스 키 하나다. 입력기가 닫히면(취소) 조합만 지우고 확정하지 않는다
 */
SW_TEST_CASE( WindowTextInputTest, AndroidConnectionReachesTheFocusOwner )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    WindowTextInputTestUtil util;
    util._pInput = &input;

    FakeAndroidTextWindow window;
    const Subscription    windowSubscription = window.registerCustomMessageHandler( SW_DELEGATE_METHOD( WindowMessageHandlerDelegate, &WindowTextInputTestUtil::onWindowMessage, &util ) );
    const Subscription    compositionSubscription =
        input.registerTextCompositionCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &WindowTextInputTestUtil::onComposition, &util ), InputKeyboardFocus::UI );
    const Subscription commitSubscription = input.registerTextInputCallback( SW_DELEGATE_METHOD( InputSubsystem::TextInputDelegate, &WindowTextInputTestUtil::onCommit, &util ), InputKeyboardFocus::UI );
    Subscription       keyboardFocus      = input.claimKeyboardFocus( InputKeyboardFocus::UI );

    using Connection = AndroidInputConnectionState;
    using ActionList = vector<AndroidTextAction>;
    window.callConnection( []( Connection& connection, ActionList& outListAction )
    { connection.setComposingText( "\xE3\x85\x8E", outListAction ); } ); // ㅎ
    window.callConnection( []( Connection& connection, ActionList& outListAction )
    { connection.setComposingText( "\xED\x95\x9C", outListAction ); } ); // 한
    SW_EXPECT_TRUE( window.processMessages() );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();
    SW_REQUIRE_EQUAL( size_t{ 2 }, util._listComposition.size() );
    SW_EXPECT_TRUE( util._listComposition[1] == "\xED\x95\x9C" );
    SW_EXPECT_TRUE( util._committed.empty() );

    window.callConnection( []( Connection& connection, ActionList& outListAction )
    { connection.commitText( "\xED\x95\x9C", outListAction ); } );
    window.callConnection( []( Connection& connection, ActionList& outListAction )
    { connection.deleteSurroundingText( 1, 0, outListAction ); } );
    SW_EXPECT_TRUE( window.processMessages() );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();
    SW_EXPECT_TRUE( util._committed == "\xED\x95\x9C" );
    SW_REQUIRE_EQUAL( size_t{ 3 }, util._listComposition.size() );
    SW_EXPECT_TRUE( util._listComposition[2].empty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, util._listKeyDown.size() );
    SW_EXPECT_TRUE( util._listKeyDown[0] == Key::Backspace );

    window.callConnection( []( Connection& connection, ActionList& outListAction )
    { connection.setComposingText( "\xEA\xB0\x80", outListAction ); } ); // 가
    window.callConnection( []( Connection& connection, ActionList& outListAction )
    { connection.cancelComposition( outListAction ); } );
    SW_EXPECT_TRUE( window.processMessages() );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();
    SW_REQUIRE_EQUAL( size_t{ 5 }, util._listComposition.size() );
    SW_EXPECT_TRUE( util._listComposition[4].empty() );
    SW_EXPECT_TRUE( util._committed == "\xED\x95\x9C" );

    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [WindowTouchSlotTest] 플랫폼 손가락 식별자는 빈 칸에 묶인다 — 비트로 접으면 겹치는 식별자(1 · 17)가 다른 칸이고, 뗀 칸은 다시 쓰고, 칸이 다 차거나 누름을 놓친 손가락은 버린다
 */
SW_TEST_CASE( WindowTouchSlotTest, PlatformTouchIdsGetDistinctSlots )
{
    FakeAndroidTextWindow window;
    const optional<uint16> first  = window.mapTouchSlot( 1, PlatformInputType::TouchDown );
    const optional<uint16> second = window.mapTouchSlot( 17, PlatformInputType::TouchDown ); // `& 0xF` 면 1 과 같은 칸이다
    SW_REQUIRE_TRUE( first.has_value() && second.has_value() );
    SW_EXPECT_TRUE( *first != *second );

    const optional<uint16> moved = window.mapTouchSlot( 17, PlatformInputType::TouchMove );
    SW_REQUIRE_TRUE( moved.has_value() );
    SW_EXPECT_EQUAL( *second, *moved );
    const optional<uint16> released = window.mapTouchSlot( 1, PlatformInputType::TouchUp );
    SW_REQUIRE_TRUE( released.has_value() );
    SW_EXPECT_EQUAL( *first, *released );
    SW_EXPECT_FALSE( window.mapTouchSlot( 1, PlatformInputType::TouchMove ).has_value() ); // 뗀 손가락은 칸이 없다
    SW_EXPECT_FALSE( window.mapTouchSlot( 99, PlatformInputType::TouchUp ).has_value() );  // 누름을 놓친 손가락

    // 칸이 다 차면 다음 손가락은 버린다(17 이 한 칸을 쥐고 있다)
    for ( int64 touchID = 100; touchID < 100 + static_cast<int64>( kMaxTouchPointerCount ) - 1; ++touchID )
    {
        SW_EXPECT_TRUE( window.mapTouchSlot( touchID, PlatformInputType::TouchDown ).has_value() );
    }
    SW_EXPECT_FALSE( window.mapTouchSlot( 500, PlatformInputType::TouchDown ).has_value() );

    // 포커스를 잃으면 칸을 모두 비운다(입력 관리자가 손가락을 놓는다) — 뗌을 놓친 손가락이 칸을 쥐고 남지 않는다
    (void)window.sendFocusEvent( true ); // 처음 포커스 상태와 상관없이 잃는 바뀜을 낸다
    (void)window.sendFocusEvent( false );
    SW_EXPECT_FALSE( window.mapTouchSlot( 17, PlatformInputType::TouchMove ).has_value() );
    SW_EXPECT_TRUE( window.mapTouchSlot( 500, PlatformInputType::TouchDown ).has_value() );
}

SW_TEST_FILE_END()
