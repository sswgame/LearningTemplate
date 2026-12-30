// InputUsersTest — 로컬 멀티의 입력 사용자: 패드 짝짓기 규칙(사용자 1 부터, 남으면 사용자 0, 끊겨도 남는 짝)과 사용자마다의 맵이 제 장치만 읽는 것(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Virtual/VirtualInputScript.h"

#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"

    #include "Engine/Platform/Window/NativeWindowEvent.h"
#endif

SW_TEST_FILE_BEGIN( TestInputUsers )

using namespace sw;

namespace
{
    /** @brief 답을 정해 둔 입력 포획 질의입니다. 사는 동안 엔진의 질의 칸을 차지하고, 사라질 때 앞의 것을 돌려놓습니다. */
    class ScopedInputCapture final : public IInputCaptureQuery
    {
    public:
        uint8 _bGameInputCaptured : 1; ///< 모달 · 로딩 화면이 떴다
        uint8 _bCursorShown : 1;       ///< 커서를 바라는 메뉴가 열렸다

        ScopedInputCapture()
            : _bGameInputCaptured{ SW_FALSE }
            , _bCursorShown{ SW_FALSE }
            , _previous{ SubsystemSlotOf<IInputCaptureQuery>::getSlot() }
        {
            SubsystemSlotOf<IInputCaptureQuery>::getSlot() = SubsystemSlot{ static_cast<IInputCaptureQuery*>( this ), nullptr };
        }
        ~ScopedInputCapture() override { SubsystemSlotOf<IInputCaptureQuery>::getSlot() = _previous; }
        ScopedInputCapture( const ScopedInputCapture& )            = delete;
        ScopedInputCapture& operator=( const ScopedInputCapture& ) = delete;

        bool isGameInputCaptured() const override { return _bGameInputCaptured == SW_TRUE; }
        bool isActionCaptured( const InputMap& /*inputMap*/, const hashed_string& /*action*/ ) const override { return false; }
        bool shouldShowCursor() const override { return _bCursorShown == SW_TRUE; }

    private:
        SubsystemSlot _previous;
    };
} // namespace

/** @brief [InputUsersTest] 패드는 사용자 1 부터 받고 남으면 사용자 0 이 받는다. 지은 짝은 패드가 끊기거나 다른 패드가 먼저 나타나도 바뀌지 않는다 */
SW_TEST_CASE( InputUsersTest, PadsPairWithUsersOnce )
{
    vector<InputUserDevices> listUser( 2 );
    listUser[0]._bKeyboardMouse = SW_TRUE;
    InputUserDevices::pairDevices( listUser, {} );
    SW_EXPECT_FALSE( listUser[0]._padIndex.has_value() || listUser[1]._padIndex.has_value() );

    InputUserDevices::pairDevices( listUser, { 1u } );
    SW_EXPECT_TRUE( listUser[1]._padIndex.has_value() && *listUser[1]._padIndex == 1u );
    SW_EXPECT_FALSE( listUser[0]._padIndex.has_value() );

    InputUserDevices::pairDevices( listUser, { 0u } ); // 1 번이 끊기고 0 번이 나타났다 — 사용자 1 의 짝은 남고 사용자 0 이 받는다
    SW_EXPECT_EQUAL( 1u, *listUser[1]._padIndex );
    SW_EXPECT_TRUE( listUser[0]._padIndex.has_value() && *listUser[0]._padIndex == 0u );

    InputUserDevices::pairDevices( listUser, { 0u, 1u, 2u } ); // 모두 짝이 있다 — 남는 패드는 아무도 쓰지 않는다
    SW_EXPECT_EQUAL( 0u, *listUser[0]._padIndex );
    SW_EXPECT_EQUAL( 1u, *listUser[1]._padIndex );
}

/** @brief [InputUsersTest] 로컬 멀티를 열면 키보드는 사용자 0 의 맵만, 패드는 짝지은 사용자의 맵만 읽는다. 닫으면 통합 맵이 다시 모두 읽고, 열린 채로 · 범위 밖은 거절한다 */
SW_TEST_CASE( InputUsersTest, EachUserReadsOnlyTheirDevices )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "users.input.xml" ),
                                          "<InputMap><layers><layer name=\"Game\"/></layers><action name=\"Jump\" layer=\"Game\"><bind source=\"Keyboard\" code=\"Space\"/><bind source=\"Gamepad\" code=\"A\"/></action></InputMap>" )
                         .has_value() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( input.getInputMap().loadSources( vector<AssetID>{ test::ScopedScratchDomain::makeID( "users.input.xml" ) } ) );
    SW_EXPECT_NULL( input.getUsers().findMap( 1 ) );
    SW_EXPECT_LOG( "InputSubsystem.LocalUsersRefused" );
    SW_EXPECT_FALSE( input.getUsers().open( 1 ) );
    SW_REQUIRE_TRUE( input.getUsers().open( 2 ) );
    SW_EXPECT_FALSE( input.getUsers().open( 2 ) );
    SW_EXPECT_EQUAL( 2u, input.getUsers().getCount() );
    InputMap* const pFirst  = input.getUsers().findMap( 0 );
    InputMap* const pSecond = input.getUsers().findMap( 1 );
    SW_REQUIRE_TRUE( pFirst == &input.getInputMap() && pSecond != nullptr );
    const hashed_string jump( "Jump" );

    // 배타 가상 입력이라 이 컴퓨터에 꽂힌 패드가 끼지 않는다.
    VirtualInputScript script;
    script.addEvent( 0, RawInputEvent::makeKeyDown( Key::Space ) );
    script.addEvent( 1, RawInputEvent::makeKeyUp( Key::Space ) );
    script.addGamepadConnection( 1, 1 );
    script.addEvent( 2, RawInputEvent::makeGamepadButtonDown( GamepadButton::A, 1 ) );
    Subscription attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive );

    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( pFirst->isActionDown( jump ) );
    SW_EXPECT_FALSE( pSecond->isActionDown( jump ) );
    input.endFrame();

    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_FALSE( pFirst->isActionDown( jump ) );
    SW_EXPECT_TRUE( pSecond->isActionDown( jump ) ); // 바인딩의 패드 0 은 "내 패드" — 짝지은 1 번이다
    input.endFrame();

    attachment.reset();
    input.getUsers().close();
    SW_EXPECT_EQUAL( 1u, input.getUsers().getCount() );
    SW_EXPECT_NULL( input.getUsers().findMap( 1 ) );
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [InputUsersTest] 새로 연 사용자의 맵은 주 사용자의 정의를 그대로 받는다 — 재배치한 키 · 꺼 둔 레이어로 시작하고, 기본으로 되돌리면 파일의 키다
 * @details 회귀: 주 맵을 글로 쓰고 다시 읽어 베끼던 때는 재배치한 키가 둘째 사용자의 기본값이 되어 "기본으로 되돌리기" 가 듣지 않았다.
 */
SW_TEST_CASE( InputUsersTest, OpenedUserKeepsTheFileDefaults )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "defaults.input.xml" ),
                                          "<InputMap><layers><layer name=\"Game\"/><layer name=\"Photo\"/></layers><action name=\"Jump\" layer=\"Game\"><bind source=\"Keyboard\" code=\"Space\"/></action></InputMap>" )
                         .has_value() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    InputMap& map = input.getInputMap();
    SW_REQUIRE_TRUE( map.loadSources( vector<AssetID>{ test::ScopedScratchDomain::makeID( "defaults.input.xml" ) } ) );
    const hashed_string jump( "Jump" );
    const hashed_string photo( "Photo" );
    SW_REQUIRE_TRUE( map.rebindSlot( jump, InputKey::fromKey( Key::J ) ) );
    map.editDef()->setLayerEnabled( photo, false );

    SW_REQUIRE_TRUE( input.getUsers().open( 2 ) );
    InputMap* const pSecond = input.getUsers().findMap( 1 );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_TRUE( pSecond->getDef().getBinding( jump, 0 )->_arrSlot[0] == InputKey::fromKey( Key::J ) );
    SW_EXPECT_FALSE( pSecond->isLayerEnabled( photo ) );
    SW_EXPECT_TRUE( pSecond->editDef()->resetActionToDefault( jump ) );
    SW_EXPECT_TRUE( pSecond->getDef().getBinding( jump, 0 )->_arrSlot[0] == InputKey::fromKey( Key::Space ) );
    SW_EXPECT_TRUE( map.getDef().getBinding( jump, 0 )->_arrSlot[0] == InputKey::fromKey( Key::J ) ); // 정의는 사용자마다의 것이다
    input.getUsers().close();
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [InputUsersTest] 패드가 없거나 끊긴 사용자는 연결되지 않은 것으로 답하고 다시 꽂으면 돌아온다. 사용자 0 은 키보드가 있어 늘 연결돼 있다 */
SW_TEST_CASE( InputUsersTest, UnpluggedPadLeavesItsUserDisconnected )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "unplug.input.xml" ), "<InputMap><layers><layer name=\"Game\"/></layers></InputMap>" ).has_value() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( input.getInputMap().loadSources( vector<AssetID>{ test::ScopedScratchDomain::makeID( "unplug.input.xml" ) } ) );
    VirtualInputScript script;
    script.addGamepadConnection( 1, 1 );
    script.addEvent( 2, RawInputEvent::makeGamepadConnection( 1, false ) );
    script.addGamepadConnection( 3, 1 );
    Subscription attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive ); // 이 컴퓨터에 꽂힌 패드가 끼지 않는다
    SW_REQUIRE_TRUE( input.getUsers().open( 2 ) );
    for ( const bool bExpected : { false, true, false, true } )
    {
        input.beginFrame( RealSeconds{ 0.016f } );
        SW_EXPECT_EQUAL( bExpected, input.getUsers().isConnected( 1 ) );
        SW_EXPECT_TRUE( input.getUsers().isConnected( 0 ) );
        input.endFrame();
    }
    SW_EXPECT_FALSE( input.getUsers().isConnected( 2 ) ); // 열지 않은 사용자다
    attachment.reset();
    input.getUsers().close();
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [InputUsersTest] 로컬 멀티가 열린 동안 바꾼 플레이어 설정은 다른 사용자의 맵에도 바로 듣는다 */
SW_TEST_CASE( InputUsersTest, SettingsChangedWhileOpenReachEveryUser )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "settings.input.xml" ), "<InputMap><layers><layer name=\"Game\"/></layers></InputMap>" ).has_value() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( input.getInputMap().loadSources( vector<AssetID>{ test::ScopedScratchDomain::makeID( "settings.input.xml" ) } ) );
    SW_REQUIRE_TRUE( input.getUsers().open( 2 ) );
    input.getInputMap().getMutableAccessibilitySettings()._bInvertY = SW_TRUE;
    SW_REQUIRE_NOT_NULL( input.getUsers().findMap( 1 ) );
    SW_EXPECT_TRUE( input.getUsers().findMap( 1 )->getAccessibilitySettings()._bInvertY == SW_TRUE );
    input.getUsers().close();
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [InputUsersTest] 방아쇠 효과는 구독이 쥔 동안만 패드에 걸린다. 혼자 하는 판은 모든 패드에 걸고, 나중에 건 쪽이 이기며, 풀리면 앞의 것으로 · 다 풀리면 꺼진 값으로 돌아간다
 * @details 패드는 연결되지 않아도 걸어 둔 값을 든다 — 장치 없이 값만 본다. 적응형 방아쇠가 없는 패드는 그 값을 장치로 내지 못할 뿐이다(`GamepadGyroTest.TriggerEffectIsResentOnConnect`).
 */
SW_TEST_CASE( InputUsersTest, TriggerEffectsLastWhileClaimed )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    GamepadTriggerEffect weapon;
    weapon._mode     = GamepadTriggerEffectMode::Weapon;
    weapon._start    = 0.25f;
    weapon._end      = 0.5f;
    weapon._strength = 1.0f;
    GamepadTriggerEffect feedback;
    feedback._mode     = GamepadTriggerEffectMode::Feedback;
    feedback._strength = 0.5f;
    const GamepadTriggerEffect off{};

    Subscription first = input.claimTriggerEffects( 0, feedback, weapon );
    for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
    {
        const GamepadDevice* const pPad = input.getGamepad( padIndex );
        SW_REQUIRE_NOT_NULL( pPad );
        SW_EXPECT_TRUE( pPad->getTriggerEffect( GamepadTrigger::Left ) == feedback ); // 혼자면 사용자 0 이 모든 패드를 쓴다
        SW_EXPECT_TRUE( pPad->getTriggerEffect( GamepadTrigger::Right ) == weapon );
    }

    Subscription second = input.claimTriggerEffects( 0, off, feedback ); // 총을 바꿨다 — 새 효과를 먼저 걸고 앞 구독을 놓는 차례
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Left ) == off );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == feedback );
    first.reset();
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == feedback ); // 앞의 것을 놓아도 나중에 건 효과가 남는다

    second.reset();
    for ( uint32 padIndex = 0; padIndex < kMaxGamepadSlot; ++padIndex )
    {
        SW_EXPECT_TRUE( input.getGamepad( padIndex )->getTriggerEffect( GamepadTrigger::Left ) == off );
        SW_EXPECT_TRUE( input.getGamepad( padIndex )->getTriggerEffect( GamepadTrigger::Right ) == off );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [InputUsersTest] 로컬 멀티에서는 방아쇠 효과가 건 사용자와 짝지은 패드에만 걸린다. 짝이 나중에 지어져도 따라가고, 다른 사람의 패드에는 걸리지 않는다 */
SW_TEST_CASE( InputUsersTest, TriggerEffectsGoToTheUsersPad )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "users.input.xml" ),
                                          "<InputMap><layers><layer name=\"Game\"/></layers><action name=\"Jump\" layer=\"Game\"><bind source=\"Keyboard\" code=\"Space\"/><bind source=\"Gamepad\" code=\"A\"/></action></InputMap>" )
                         .has_value() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( input.getInputMap().loadSources( vector<AssetID>{ test::ScopedScratchDomain::makeID( "users.input.xml" ) } ) );
    SW_REQUIRE_TRUE( input.getUsers().open( 2 ) );
    GamepadTriggerEffect weapon;
    weapon._mode     = GamepadTriggerEffectMode::Weapon;
    weapon._strength = 1.0f;

    Subscription claim = input.claimTriggerEffects( 1, GamepadTriggerEffect{}, weapon );
    SW_EXPECT_TRUE( input.getGamepad( 1 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} ); // 사용자 1 은 아직 패드가 없다

    // 배타 가상 입력이라 이 컴퓨터에 꽂힌 패드가 끼지 않는다.
    VirtualInputScript script;
    script.addGamepadConnection( 0, 1 );
    Subscription attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive );
    input.beginFrame( RealSeconds{ 0.016f } ); // 1 번 패드가 사용자 1 과 짝지어지고 걸어 둔 효과가 따라간다
    SW_EXPECT_TRUE( input.getGamepad( 1 )->getTriggerEffect( GamepadTrigger::Right ) == weapon );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} ); // 다른 사람의 패드
    input.endFrame();

    claim.reset();
    SW_EXPECT_TRUE( input.getGamepad( 1 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} );
    attachment.reset();
    input.getUsers().close();
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [InputUsersTest] UI 가 입력을 쥔 동안에는 방아쇠 효과가 꺼지고 놓으면 되걸린다. 쥔 동안 새로 건 효과도 놓은 뒤에 걸린다
 * @details 회귀: 일시정지 메뉴가 뜨면 플레이어 틱이 멈춰 효과를 풀 자리가 없어 메뉴 위에서도 방아쇠가 걸렸다. 그 메뉴는 모달이 아니라 커서만 바란다.
 */
SW_TEST_CASE( InputUsersTest, TriggerEffectsRestWhileUIOwnsInput )
{
    ScopedInputCapture capture;
    InputSubsystem     input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    GamepadTriggerEffect weapon;
    weapon._mode       = GamepadTriggerEffectMode::Weapon;
    weapon._strength   = 1.0f;
    Subscription claim = input.claimTriggerEffects( 0, GamepadTriggerEffect{}, weapon );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == weapon );

    for ( const bool bModal : { true, false } ) // 모달 · 로딩, 커서를 바라는 메뉴
    {
        capture._bGameInputCaptured = bModal ? SW_TRUE : SW_FALSE;
        capture._bCursorShown       = bModal ? SW_FALSE : SW_TRUE;
        input.beginFrame( RealSeconds{ 0.016f } );
        SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} );
        input.endFrame();

        capture._bGameInputCaptured = SW_FALSE;
        capture._bCursorShown       = SW_FALSE;
        input.beginFrame( RealSeconds{ 0.016f } );
        SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == weapon );
        input.endFrame();
    }

    capture._bCursorShown = SW_TRUE;
    weapon._strength      = 0.5f;
    claim                 = input.claimTriggerEffects( 0, GamepadTriggerEffect{}, weapon );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} );
    capture._bCursorShown = SW_FALSE;
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == weapon );
    input.endFrame();
    claim.reset();
    InputSubsystemTestAccess::shutdown( input );
}

#if defined( SW_PLATFORM_WINDOWS )
/**
 * @brief [InputUsersTest] 창이 포커스를 잃으면 방아쇠 효과가 꺼지고, 배타 가상 입력이 붙어 있으면 포커스가 없어도 걸린다
 * @details 회귀: 무인 시나리오는 창이 숨어 포커스가 없어 건 효과가 늘 꺼진 값이었다. 포커스는 Win32 메시지로 잃게 한다(판정은 플랫폼과 무관한 코드다).
 */
SW_TEST_CASE( InputUsersTest, TriggerEffectsFollowFocusUnlessInputIsVirtual )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    GamepadTriggerEffect weapon;
    weapon._mode       = GamepadTriggerEffectMode::Weapon;
    weapon._strength   = 1.0f;
    Subscription claim = input.claimTriggerEffects( 0, GamepadTriggerEffect{}, weapon );

    NativeWindowEvent focusLost;
    focusLost._message = WM_KILLFOCUS;
    input.processNativeEvent( focusLost );
    SW_REQUIRE_FALSE( input.isWindowFocused() );
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} );
    input.endFrame();

    VirtualInputScript script;
    Subscription       attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive );
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_FALSE( input.isWindowFocused() );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == weapon );
    input.endFrame();

    attachment.reset();
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( input.getGamepad( 0 )->getTriggerEffect( GamepadTrigger::Right ) == GamepadTriggerEffect{} );
    input.endFrame();
    claim.reset();
    InputSubsystemTestAccess::shutdown( input );
}
#endif

/**
 * @brief [InputUsersTest] 입력 맵 파일은 방아쇠를 축 이름(`RightTrigger`)으로 묶고, 방아쇠가 눌림 문턱을 넘으면 그 액션이 눌린다. 슬롯 글(`Gamepad.RightTrigger`)도 같은 이름으로 오간다
 * @details 결함: 파일의 패드 이름은 버튼 열거만 받아 방아쇠에 액션을 묶을 수 없었다 — 적응형 방아쇠 효과를 건 방아쇠로 쏠 수 없었다.
 */
SW_TEST_CASE( InputUsersTest, TriggerBindsAsButtonByAxisName )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "trigger.input.xml" ),
                                          "<InputMap><layers><layer name=\"Game\"/></layers><action name=\"Fire\" layer=\"Game\" trigger=\"Down\"><bind source=\"Gamepad\" code=\"RightTrigger\"/></action></InputMap>" )
                         .has_value() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    SW_REQUIRE_TRUE( input.getInputMap().loadSources( vector<AssetID>{ test::ScopedScratchDomain::makeID( "trigger.input.xml" ) } ) );
    const hashed_string fire( "Fire" );

    VirtualInputScript script;
    script.addGamepadConnection( 0 );
    script.addGamepadAxis( 0, static_cast<uint16>( GamepadDevice::Axis::RightTrigger ), 0.25f ); // 눌림 문턱(0.5) 아래
    script.addGamepadAxis( 1, static_cast<uint16>( GamepadDevice::Axis::RightTrigger ), 0.75f );
    Subscription attachment = input.attachVirtualInput( script, VirtualInputMode::Exclusive );

    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_FALSE( input.getInputMap().isActionDown( fire ) );
    input.endFrame();
    input.beginFrame( RealSeconds{ 0.016f } );
    SW_EXPECT_TRUE( input.getInputMap().isActionDown( fire ) );
    input.endFrame();
    attachment.reset();

    InputKey slot{};
    SW_REQUIRE_TRUE( InputKey::tryParse( "Gamepad.RightTrigger", slot ) );
    SW_EXPECT_TRUE( slot._deviceType == InputDeviceType::Gamepad );
    SW_EXPECT_EQUAL( GamepadDevice::kRightTriggerControl, slot._controlIndex );
    SW_EXPECT_TRUE( InputKey::toText( slot ) == "Gamepad.RightTrigger" );
    SW_EXPECT_FALSE( InputKey::tryParse( "Gamepad.RightX", slot ) ); // 방아쇠가 아닌 축은 버튼으로 읽지 않는다
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
