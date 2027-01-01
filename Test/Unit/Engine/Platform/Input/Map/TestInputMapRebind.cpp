#include "pch.h"

#include "Engine/Platform/Input/Device/KeyboardDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/Platform/Input/Map/InputMapTestAccess.h"

SW_TEST_FILE_BEGIN( TestInputMapRebind )

using namespace sw;

namespace
{
    struct InputMapRebindTestUtil
    {
        static bool hasChord( const InputMap& map, const utf8* pAction, uint32 bindIndex, Key key, ModifierKey modifierMask )
        {
            const ActionBinding* pBinding = map.getDef().getBinding( hashed_string( pAction ), bindIndex );
            return pBinding != nullptr && pBinding->_arrSlot[0] == InputKey::fromKey( key ) && pBinding->_modifierMask == modifierMask;
        }
    };
    using Util = InputMapRebindTestUtil;
} // namespace

// 결함: 겹침은 상대의 모든 바인딩에서 찾는데 맞바꾸기는 첫 키보드 바인딩만 고쳐, 바꾼 뒤에도 겹쳐 한 번 눌러 둘 다 발화했다.
SW_TEST_CASE( InputMapRebindTest, SwapChangesTheBindingThatConflicts )
{
    InputMap    map;
    const ModifierKey ctrl = ModifierKey::Ctrl;
    map.editDef()->bindShortcut( hashed_string( "A" ), Key::A, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bindShortcut( hashed_string( "B" ), Key::B, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bindShortcut( hashed_string( "B" ), Key::C, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    SW_REQUIRE_TRUE( map.editDef()->swapKeyShortcut( hashed_string( "A" ), 0, hashed_string( "B" ), Key::C, ctrl ) );

    SW_EXPECT_TRUE( Util::hasChord( map, "A", 0, Key::C, ctrl ) );
    SW_EXPECT_TRUE( Util::hasChord( map, "B", 0, Key::B, ctrl ) ); // 겹치지 않던 바인딩은 그대로다
    SW_EXPECT_TRUE( Util::hasChord( map, "B", 1, Key::A, ctrl ) );
    hashed_string conflict;
    SW_EXPECT_FALSE( map.getDef().tryGetSameLayerInputConflict( hashed_string( "A" ), 0, conflict ) );
}

// 상대에게 그 입력이 없으면 맞바꿀 것이 없다. 아무것도 바뀌지 않는다.
SW_TEST_CASE( InputMapRebindTest, SwapRefusesWhenTheOtherDoesNotHoldTheInput )
{
    InputMap    map;
    const ModifierKey ctrl = ModifierKey::Ctrl;
    map.editDef()->bindShortcut( hashed_string( "A" ), Key::A, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bindShortcut( hashed_string( "B" ), Key::B, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    SW_EXPECT_FALSE( map.editDef()->swapKeyShortcut( hashed_string( "A" ), 0, hashed_string( "B" ), Key::C, ctrl ) );
    SW_EXPECT_FALSE( map.editDef()->swapKeyShortcut( hashed_string( "A" ), 0, hashed_string( "Nobody" ), Key::B, ctrl ) );
    SW_EXPECT_FALSE( map.editDef()->swapKeyShortcut( hashed_string( "Nobody" ), 0, hashed_string( "B" ), Key::B, ctrl ) );
    SW_EXPECT_TRUE( Util::hasChord( map, "A", 0, Key::A, ctrl ) );
    SW_EXPECT_TRUE( Util::hasChord( map, "B", 0, Key::B, ctrl ) );
}

// 결함: 상대를 먼저 고치고 자기 쪽이 실패하면 절반만 바뀌었다 - 어느 쪽이 실패해도 그대로다.
SW_TEST_CASE( InputMapRebindTest, SwapChangesNothingWhenOneSideCannotChange )
{
    SW_EXPECT_LOG( "InputMap.RebindBindingNotKeyboard" );
    InputMap    map;
    const ModifierKey ctrl = ModifierKey::Ctrl;
    map.editDef()->bind( hashed_string( "Pad" ), InputKey::fromGamepadButton( GamepadButton::RightShoulder, 0 ), ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bindShortcut( hashed_string( "B" ), Key::B, ctrl, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    SW_EXPECT_FALSE( map.editDef()->swapKeyShortcut( hashed_string( "Pad" ), 0, hashed_string( "B" ), Key::B, ctrl ) );
    SW_EXPECT_TRUE( Util::hasChord( map, "B", 0, Key::B, ctrl ) );
    const ActionBinding* pPad = map.getDef().getBinding( hashed_string( "Pad" ), 0 );
    SW_REQUIRE_NOT_NULL( pPad );
    SW_EXPECT_TRUE( pPad->_arrSlot[0]._deviceType == InputDeviceType::Gamepad );
}

// 키가 없는 자리(Key::Unknown)는 누를 수 없으므로 서로 겹치지 않는다. 키를 주면 그때부터 겹침을 본다.
SW_TEST_CASE( InputMapRebindTest, EmptyKeySlotsDoNotConflict )
{
    InputMap            map;
    const InputKey      empty = InputKey::fromKey( Key::Unknown );
    const hashed_string layer( "Gameplay" );
    map.editDef()->bind( hashed_string( "A" ), empty, ActionTrigger::Pressed, layer );
    map.editDef()->bind( hashed_string( "B" ), empty, ActionTrigger::Pressed, layer );
    map.editDef()->bind( hashed_string( "C" ), Key::C, ActionTrigger::Pressed, layer );

    hashed_string conflict;
    SW_EXPECT_FALSE( map.getDef().tryGetSameLayerInputConflict( hashed_string( "A" ), 0, conflict ) );
    SW_REQUIRE_TRUE( map.editDef()->rebindKeyShortcut( hashed_string( "A" ), 0, Key::C, ModifierKey::None ) );
    SW_EXPECT_TRUE( map.getDef().tryGetSameLayerInputConflict( hashed_string( "A" ), 0, conflict ) );
    SW_EXPECT_TRUE( conflict == hashed_string( "C" ) );
}

// 지우기는 세 목록(현재 · 기본 · 상태)에서 함께 지운다. 기본 목록이 어긋나면 되돌리기가 다른 바인딩을 살린다.
SW_TEST_CASE( InputMapRebindTest, RemoveBindingKeepsTheListsAligned )
{
    InputMap            map;
    const hashed_string action( "Jump" );
    map.editDef()->bind( action, Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( action, Key::B, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( action, Key::C, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    SW_EXPECT_FALSE( map.editDef()->removeBinding( action, 3 ) );
    SW_EXPECT_FALSE( map.editDef()->removeBinding( hashed_string( "Nobody" ), 0 ) );
    SW_REQUIRE_TRUE( map.editDef()->removeBinding( action, 1 ) );

    SW_REQUIRE_EQUAL( uint32{ 2 }, map.getDef().getBindingCount( action ) );
    SW_EXPECT_TRUE( Util::hasChord( map, "Jump", 1, Key::C, ModifierKey::None ) );
    const ActionBinding* pDefault = map.getDef().getDefaultBinding( action, 1 );
    SW_REQUIRE_NOT_NULL( pDefault );
    SW_EXPECT_TRUE( pDefault->_arrSlot[0] == InputKey::fromKey( Key::C ) );
}

// 지운 액션의 핸들은 무효이고, 같은 이름을 다시 만들면 비어 있는 새 액션이다. 남은 액션의 순서(저장 순서)는 그대로다.
SW_TEST_CASE( InputMapRebindTest, RemoveActionInvalidatesHandlesAndKeepsOrder )
{
    InputMap map;
    map.editDef()->bind( hashed_string( "A" ), Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "B" ), Key::B, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "C" ), Key::C, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    const ActionHandle handle = map.getActionHandle( hashed_string( "B" ) );

    SW_EXPECT_FALSE( map.editDef()->removeAction( hashed_string( "Nobody" ) ) );
    SW_REQUIRE_TRUE( map.editDef()->removeAction( hashed_string( "B" ) ) );

    SW_EXPECT_FALSE( map.getDef().hasAction( hashed_string( "B" ) ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, map.getDef().getActionNames().size() );
    SW_EXPECT_TRUE( map.getDef().getActionNames()[0] == hashed_string( "A" ) );
    SW_EXPECT_TRUE( map.getDef().getActionNames()[1] == hashed_string( "C" ) );
    SW_EXPECT_FALSE( InputMapTestAccess::isActionDown( map, handle ) );

    map.editDef()->createAction( hashed_string( "B" ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, map.getDef().getBindingCount( hashed_string( "B" ) ) );
    SW_EXPECT_TRUE( map.getActionHandle( hashed_string( "B" ) )._generation != handle._generation );
}

// 레이어 옮기기는 이미 있는 레이어로만 간다. 기본 바인딩도 함께 옮겨 되돌려도 다른 레이어로 돌아가지 않는다.
SW_TEST_CASE( InputMapRebindTest, SetBindingLayerNeedsAnExistingLayer )
{
    InputMap            map;
    const hashed_string action( "Jump" );
    map.editDef()->bind( action, Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->registerLayer( hashed_string( "Menu" ) );

    SW_EXPECT_FALSE( map.editDef()->setBindingLayer( action, 0, hashed_string( "Nowhere" ) ) );
    SW_EXPECT_FALSE( map.editDef()->setBindingLayer( action, 1, hashed_string( "Menu" ) ) );
    SW_REQUIRE_TRUE( map.editDef()->setBindingLayer( action, 0, hashed_string( "Menu" ) ) );
    SW_EXPECT_TRUE( map.getDef().findBindingLayer( action, 0 ) == hashed_string( "Menu" ) );
    SW_EXPECT_TRUE( map.editDef()->resetActionToDefault( action ) );
    SW_EXPECT_TRUE( map.getDef().findBindingLayer( action, 0 ) == hashed_string( "Menu" ) );
}

// 덮어쓰기는 상대 바인딩을 지운다. 슬롯만 비우면 `Unknown` 키가 저장되어 다음 읽기가 맵 전체를 거절한다.
SW_TEST_CASE( InputMapRebindTest, OverrideRemovesTheConflictingBinding )
{
    InputMap map;
    map.editDef()->bind( hashed_string( "Jump" ), Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "Fire" ), Key::B, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    SW_REQUIRE_TRUE( map.rebindWithResolution( hashed_string( "Jump" ), InputKey::fromKey( Key::B ), ConflictResolution::Override ) );

    SW_EXPECT_TRUE( Util::hasChord( map, "Jump", 0, Key::B, ModifierKey::None ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, map.getDef().getBindingCount( hashed_string( "Fire" ) ) );
    SW_EXPECT_NULL( map.getDef().getDefaultBinding( hashed_string( "Fire" ), 0 ) );
}

// 보조 바인딩 더하기도 세 목록(현재 · 기본 · 상태)에 함께 넣는다. 기본 목록만 짧으면 인덱스로 찾는 기본값이 다른 바인딩을 가리킨다.
SW_TEST_CASE( InputMapRebindTest, AddSecondaryKeepsTheListsAligned )
{
    InputMap map;
    map.editDef()->bind( hashed_string( "Jump" ), Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "Fire" ), Key::B, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    SW_REQUIRE_TRUE( map.rebindWithResolution( hashed_string( "Jump" ), InputKey::fromKey( Key::B ), ConflictResolution::AddSecondary ) );

    SW_REQUIRE_EQUAL( uint32{ 2 }, map.getDef().getBindingCount( hashed_string( "Jump" ) ) );
    SW_EXPECT_TRUE( Util::hasChord( map, "Jump", 1, Key::B, ModifierKey::None ) );
    const ActionBinding* pDefault = map.getDef().getDefaultBinding( hashed_string( "Jump" ), 1 );
    SW_REQUIRE_NOT_NULL( pDefault );
    SW_EXPECT_TRUE( pDefault->_arrSlot[0] == InputKey::fromKey( Key::B ) );
}

// 트리거 바꾸기도 다른 속성 편집처럼 기본 목록에 쓴다. 쓰지 않으면 되돌리기가 트리거만 옛 값으로 돌린다.
SW_TEST_CASE( InputMapRebindTest, SetBindingTriggerSurvivesResetToDefault )
{
    InputMap            map;
    const hashed_string action( "Jump" );
    map.editDef()->bind( action, Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    SW_EXPECT_FALSE( map.editDef()->setBindingTrigger( action, 0, ActionTrigger::Count ) );
    SW_REQUIRE_TRUE( map.editDef()->setBindingTrigger( action, 0, ActionTrigger::Released ) );
    SW_EXPECT_TRUE( map.editDef()->resetActionToDefault( action ) );
    SW_EXPECT_TRUE( map.getDef().getBindingTrigger( action, 0 ) == ActionTrigger::Released );
}

// 콜백이 다른 액션을 지워도 갱신은 맵을 다 평가한 뒤 목록 순서로 부르므로 지운 액션의 콜백은 오지 않는다. 해시 맵을 훑으며 부르면 지운 칸을 밟았다.
SW_TEST_CASE( InputMapRebindTest, CallbackRemovingAnotherActionSkipsIt )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    InputMap map;
    map.setInputSubsystem( &input );
    map.editDef()->bind( hashed_string( "First" ), Key::Z, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( hashed_string( "Second" ), Key::Z, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    uint32             firstCount  = 0;
    uint32             secondCount = 0;
    const Subscription first       = map.bindActionCallback( hashed_string( "First" ), [&map, &firstCount]()
    {
        ++firstCount;
        (void)map.editDef()->removeAction( hashed_string( "Second" ) );
    } );
    const Subscription second      = map.bindActionCallback( hashed_string( "Second" ), [&secondCount]() { ++secondCount; } );

    input.beginFrame( RealSeconds{ 1.0f / 60.0f } );
    input.getKeyboard()->setKeyDown( Key::Z, true );
    map.update( 1.0f / 60.0f );
    input.endFrame();

    SW_EXPECT_EQUAL( uint32{ 1 }, firstCount );
    SW_EXPECT_EQUAL( uint32{ 0 }, secondCount );
    InputSubsystemTestAccess::shutdown( input );
}

// 자동화 액션 단계와 시나리오 녹화가 함께 쓰는 고르기다. 바인딩 순서의 첫 것을 받고, 장치를 고르면 그 장치의 첫 것을 받는다.
SW_TEST_CASE( InputMapRebindTest, FindFirstBindingFollowsOrderAndDevice )
{
    InputMap            map;
    const hashed_string action( "Jump" );
    map.editDef()->bind( action, Key::A, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
    map.editDef()->bind( action, InputKey::fromGamepadButton( GamepadButton::RightShoulder, 0 ), ActionTrigger::Pressed, hashed_string( "Gameplay" ) );

    const ActionBinding* pAny = map.getDef().findFirstBinding( action, &ActionBinding::isButton, nullopt );
    SW_REQUIRE_NOT_NULL( pAny );
    SW_EXPECT_TRUE( pAny->_arrSlot[0] == InputKey::fromKey( Key::A ) );
    const ActionBinding* pPad = map.getDef().findFirstBinding( action, &ActionBinding::isButton, InputDeviceType::Gamepad );
    SW_REQUIRE_NOT_NULL( pPad );
    SW_EXPECT_TRUE( pPad->_arrSlot[0]._deviceType == InputDeviceType::Gamepad );
    SW_EXPECT_NULL( map.getDef().findFirstBinding( action, &ActionBinding::isButton, InputDeviceType::Mouse ) );
    SW_EXPECT_NULL( map.getDef().findFirstBinding( action, &ActionBinding::isAxis, nullopt ) );
    SW_EXPECT_NULL( map.getDef().findFirstBinding( hashed_string( "Nobody" ), &ActionBinding::isButton, nullopt ) );
}

SW_TEST_FILE_END()
