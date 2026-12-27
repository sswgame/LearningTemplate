// InputMapXML · InputRemapSerializer — 바인딩 원소 스키마(InputMapParams.h)의 종류마다 왕복, 사용자 바인딩(기본에서 바뀐 액션만)의 저장 · 읽기 · 거절(nogpu).
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"

#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInputMapXML )

namespace
{
    /** @brief 형식이 담는 바인딩 종류를 모두 가진 맵을 만듭니다. */
    void fillEveryBindingKind( sw::InputMap& map )
    {
        using namespace sw;
        map.bind( hashed_string( "Jump" ), Key::Space, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
        map.bind( hashed_string( "Fire" ), InputKey::fromGamepadButton( GamepadButton::RightShoulder, 1 ), ActionTrigger::HoldThreshold, hashed_string( "Gameplay" ) );
        (void)map.setBindingTriggerTime( hashed_string( "Fire" ), 0, Duration::fromSeconds( 0.4 ) );
        map.bindShortcut( hashed_string( "Save" ), Key::S, static_cast<uint8>( ModifierKey::Ctrl | ModifierKey::Shift ), ActionTrigger::Pressed, hashed_string( "Editor" ) );
        map.bindAxis1DComposite( hashed_string( "Zoom" ), InputKey::fromKey( Key::Q ), InputKey::fromKey( Key::E ), hashed_string( "Gameplay" ), ActionTrigger::Down );
        map.bindVector2D( hashed_string( "Move" ), Key::W, Key::S, Key::A, Key::D, 0.1f, hashed_string( "Gameplay" ) );
        map.bindGamepadStick2D( hashed_string( "Look" ), GamepadStick::Right, 0.2f, hashed_string( "Gameplay" ), 1, 0.9f, 2.0f, float2{ 1.0f, -1.0f }, true, GamepadStickAxis::Y );
        map.bindChord( hashed_string( "Reload" ), Key::LeftControl, Key::R, ActionTrigger::Pressed, hashed_string( "Debug" ) );
        map.bindMouseDelta( hashed_string( "Aim" ), 0.5f, hashed_string( "Gameplay" ) );
        map.bindMouseWheel( hashed_string( "Scroll" ), 2.0f, hashed_string( "Gameplay" ) );
        map.bindAnyKey( hashed_string( "Start" ), hashed_string( "Title" ) );
        map.bind( hashed_string( "GyroHoldTest" ), InputKey::fromTouch( 1 ), ActionTrigger::Down, hashed_string( "Gameplay" ) );
        map.bindGamepadGyro( hashed_string( "GyroLook" ), 7.5f, 1.5f, hashed_string( "GyroHoldTest" ), hashed_string( "Gameplay" ), 1 );
    }

    /** @brief 맵의 모든 액션을 `<action>` 원소로 쓴 글입니다. */
    sw::string writeEveryAction( const sw::InputMap& map )
    {
        sw::XMLDocument   doc;
        const sw::XMLNode root = doc.appendRoot( "UserBindings" );
        for ( const sw::hashed_string& action : map.getActionNames() )
        {
            SW_EXPECT_TRUE( sw::InputMapXML::writeAction( root, map, action ) );
        }
        return doc.saveToString();
    }

    /** @brief 맵을 사용자 바인딩 파일로 쓰고 그 글을 돌려줍니다. */
    sw::string saveText( const sw::InputMap& map, const sw::AbsolutePath& path )
    {
        sw::string text;
        SW_EXPECT_TRUE( sw::InputRemapSerializer::save( map, path ) && sw::FileUtil::readTextFile( path, text ).has_value() );
        return text;
    }
} // namespace

/**
 * @brief [InputMapXMLTest] 종류 표의 줄이 종류와 맞는다 — 원소 이름은 그 종류로 돌아오고(단축키는 `bind` 라 단일 슬롯), 리바인드 슬롯은 충돌 슬롯 안이다
 * @details 변이: 목록(`SW_BINDING_KIND_LIST`)의 줄 칸이 밀리면(이름 · 슬롯 수 · 장치) 아래 값이 달라진다.
 */
SW_TEST_CASE( InputMapXMLTest, BindingKindTableRowsMatchKinds )
{
    using namespace sw;
    for ( const BindingKind kind : EnumRange<BindingKind>{} )
    {
        const string_view name{ BindingKinds::toName( kind ) };
        SW_EXPECT_FALSE( name.empty() );
        const BindingKind parsed       = BindingKinds::fromName( name );
        const bool        bSharedName  = kind == BindingKind::Shortcut && parsed == BindingKind::SingleSlot;
        const bool        bNameMatches = parsed == kind || bSharedName;
        SW_EXPECT_TRUE( bNameMatches );
        const optional<uint32> rebindSlot = BindingKinds::findRebindSlotIndex( kind );
        SW_EXPECT_TRUE( rebindSlot.has_value() == false || *rebindSlot < BindingKinds::getConflictSlotCount( kind ) );
    }
    SW_EXPECT_EQUAL( uint32( 4 ), BindingKinds::getConflictSlotCount( BindingKind::Vector2DComposite ) );
    SW_EXPECT_TRUE( BindingKinds::findRebindSlotIndex( BindingKind::Chord ) == optional<uint32>{ 1u } ); // 방아쇠 슬롯
    SW_EXPECT_TRUE( BindingKinds::isRelative( BindingKind::MouseWheel1D ) );
    SW_EXPECT_FALSE( BindingKinds::isRelative( BindingKind::GamepadStick2D ) );
    SW_EXPECT_FALSE( BindingKinds::canHoldSlot( BindingKind::Chord, InputKey::fromGamepadButton( GamepadButton::RightShoulder, 0 ) ) );
    SW_EXPECT_TRUE( BindingKinds::canHoldSlot( BindingKind::SingleSlot, InputKey::fromGamepadButton( GamepadButton::RightShoulder, 0 ) ) );
}

/**
 * @brief [InputMapXMLTest] 종류마다의 바인딩 원소가 같은 글로 왕복한다 — 장치 · 수정 키 · 스틱 칸 · 공통 칸(발화 시간)
 */
SW_TEST_CASE( InputMapXMLTest, ActionElementRoundTripEveryKind )
{
    sw::InputMap map;
    fillEveryBindingKind( map );
    const sw::string first = writeEveryAction( map );

    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( first, "first" ) );
    sw::ValidationContext context( "first" );
    bool                  bValid = true;
    sw::InputMap          reread;
    for ( const sw::XMLNode actionNode : doc.getRoot( "UserBindings" ).children( "action" ) )
    {
        sw::InputMapXML::readAction( reread, actionNode, sw::hashed_string{}, context, bValid );
    }
    SW_REQUIRE_TRUE( context.report() && bValid );
    const sw::ActionBinding* pLook = reread.getBinding( sw::hashed_string( "Look" ), 0 );
    SW_REQUIRE_TRUE( pLook != nullptr );
    SW_EXPECT_TRUE( pLook->_stick == sw::GamepadStick::Right && pLook->_stickAxis == sw::GamepadStickAxis::Y && pLook->_bScaleByDelta );
    const sw::ActionBinding* pSave = reread.getBinding( sw::hashed_string( "Save" ), 0 );
    SW_REQUIRE_TRUE( pSave != nullptr );
    SW_EXPECT_TRUE( pSave->_kind == sw::BindingKind::Shortcut && pSave->_modifierMask == static_cast<uint8>( sw::ModifierKey::Ctrl | sw::ModifierKey::Shift ) );
    SW_EXPECT_EQUAL( first, writeEveryAction( reread ) );
}

/**
 * @brief [InputMapXMLTest] 사용자 바인딩은 기본에서 바뀐 액션만 적고, 같은 기본을 가진 맵에 읽으면 현재 값만 바뀐다(기본은 그대로라 되돌릴 수 있다)
 * @details 변이: 저장이 모든 액션을 적으면 `Move` 단언이, 읽기가 기본까지 바꾸면 되돌린 뒤의 단언이 진다.
 */
SW_TEST_CASE( InputMapXMLTest, UserBindingsKeepOnlyRemappedActions )
{
    const sw::hashed_string jump( "Jump" );
    const sw::hashed_string reload( "Reload" );
    sw::InputMap            map;
    fillEveryBindingKind( map );
    SW_REQUIRE_TRUE( map.rebindKey( jump, sw::Key::J ) );
    SW_REQUIRE_TRUE( map.rebindKey( reload, sw::Key::T ) ); // 조합 키는 방아쇠만 바뀐다
    SW_EXPECT_TRUE( map.isActionRemapped( jump ) && map.isActionRemapped( reload ) );
    SW_EXPECT_FALSE( map.isActionRemapped( sw::hashed_string( "Move" ) ) );

    const sw::string first = saveText( map, sw::test::makeScratchPath( "remapped.xml" ) );
    SW_EXPECT_TRUE( first.find( "\"Jump\"" ) != sw::string::npos && first.find( "\"Reload\"" ) != sw::string::npos );
    SW_EXPECT_TRUE( first.find( "\"Move\"" ) == sw::string::npos );

    sw::InputMap reread;
    fillEveryBindingKind( reread );
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::load( reread, sw::test::makeScratchPath( "remapped.xml" ) ) );
    const sw::ActionBinding* pJump    = reread.getBinding( jump, 0 );
    const sw::ActionBinding* pDefault = reread.getDefaultBinding( jump, 0 );
    SW_REQUIRE_TRUE( pJump != nullptr && pDefault != nullptr );
    SW_EXPECT_TRUE( pJump->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::J ) );
    SW_EXPECT_TRUE( pDefault->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::Space ) );
    SW_EXPECT_EQUAL( first, saveText( reread, sw::test::makeScratchPath( "remapped_again.xml" ) ) );

    SW_EXPECT_TRUE( reread.resetActionToDefault( jump ) );
    SW_EXPECT_TRUE( reread.getBinding( jump, 0 )->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::Space ) );
    SW_EXPECT_FALSE( reread.isActionRemapped( jump ) );
}

/**
 * @brief [InputMapXMLTest] 바꾼 것이 없으면 저장이 파일을 지우고, 파일이 없는 읽기는 성공이다(재배치하지 않은 플레이어)
 */
SW_TEST_CASE( InputMapXMLTest, SaveWithoutRemapRemovesTheFile )
{
    const sw::AbsolutePath path = sw::test::makeScratchPath( "noremap.xml" );
    sw::InputMap           map;
    fillEveryBindingKind( map );
    SW_REQUIRE_TRUE( map.rebindKey( sw::hashed_string( "Jump" ), sw::Key::J ) );
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::save( map, path ) );
    SW_EXPECT_TRUE( sw::FileUtil::exists( path ) );

    map.resetAllBindingsToDefault();
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::save( map, path ) );
    SW_EXPECT_FALSE( sw::FileUtil::exists( path ) );
    SW_EXPECT_TRUE( sw::InputRemapSerializer::load( map, path ) );
}

/**
 * @brief [InputMapXMLTest] 맵과 맞지 않는 액션(없는 액션 · 바인딩 수 · 없는 레이어)은 알리고 그 액션만 기본으로 둔다. 나머지 재배치는 남는다
 * @details 변이: 낡은 액션 하나로 읽기 전체를 버리면 `Save` 단언이, 수가 다른 액션을 덮으면 `Jump` 단언이 진다.
 */
SW_TEST_CASE( InputMapXMLTest, StaleActionsKeepDefaults )
{
    SW_EXPECT_LOG( "InputMap.UserBindingsStale" );
    SW_EXPECT_LOG( "InputMap.UserBindingsUnknownLayer" );
    const sw::AbsolutePath path = sw::test::makeScratchPath( "stale.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "<UserBindings>"
                                                    "<action name=\"Ghost\"><bind source=\"Key\" code=\"G\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Jump\"><bind source=\"Key\" code=\"J\" layer=\"Gameplay\"/><bind source=\"Key\" code=\"K\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Fire\"><bind source=\"Key\" code=\"B\" layer=\"Nowhere\"/></action>"
                                                    "<action name=\"Save\"><bind source=\"Key\" code=\"S\" modifier=\"Ctrl+Alt\" layer=\"Editor\"/></action>"
                                                    "</UserBindings>" )
                         .has_value() );
    const sw::hashed_string jump( "Jump" );
    const sw::hashed_string fire( "Fire" );
    const sw::hashed_string save( "Save" );
    sw::InputMap            map;
    map.bind( jump, sw::Key::Space, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );
    map.bind( fire, sw::Key::F, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );
    map.bindShortcut( save, sw::Key::S, static_cast<uint8>( sw::ModifierKey::Ctrl ), sw::ActionTrigger::Pressed, sw::hashed_string( "Editor" ) );

    SW_REQUIRE_TRUE( sw::InputRemapSerializer::load( map, path ) );
    SW_EXPECT_FALSE( map.hasAction( sw::hashed_string( "Ghost" ) ) );
    SW_EXPECT_FALSE( map.isActionRemapped( jump ) || map.isActionRemapped( fire ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, map.getBindingCount( jump ) );
    const sw::ActionBinding* pSave = map.getBinding( save, 0 );
    SW_REQUIRE_TRUE( pSave != nullptr );
    SW_EXPECT_EQUAL( static_cast<uint8>( sw::ModifierKey::Ctrl | sw::ModifierKey::Alt ), pSave->_modifierMask );
}

/**
 * @brief [InputMapXMLTest] 데드존을 적지 않은 스틱은 비운 채 읽고 비운 채 쓴다(엔진 입력 설정 `_stickDeadzone` 을 따른다). 적은 값은 그대로 남는다
 * @details 변이: 읽기가 빈 칸을 숫자로 채우면 첫 단언이, 저장이 값을 적으면 마지막 단언이 진다. 그러면 설정을 바꿔도 저장했던 맵은 옛 값을 쥔다.
 */
SW_TEST_CASE( InputMapXMLTest, StickWithoutDeadzoneFollowsEngineSetting )
{
    const sw::AbsolutePath path = sw::test::makeScratchPath( "stickdeadzone.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "<UserBindings>"
                                                    "<action name=\"Move\"><stick stick=\"Left\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Nav\"><stick stick=\"Right\" deadzone=\"0.35\" layer=\"Gameplay\"/></action>"
                                                    "</UserBindings>" )
                         .has_value() );
    sw::InputMap map;
    map.bindGamepadStick2D( sw::hashed_string( "Move" ), sw::GamepadStick::Left, 0.5f, sw::hashed_string( "Gameplay" ) );
    map.bindGamepadStick2D( sw::hashed_string( "Nav" ), sw::GamepadStick::Right, 0.5f, sw::hashed_string( "Gameplay" ) );
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::load( map, path ) );
    const sw::ActionBinding* pMove = map.getBinding( sw::hashed_string( "Move" ), 0 );
    const sw::ActionBinding* pNav  = map.getBinding( sw::hashed_string( "Nav" ), 0 );
    SW_REQUIRE_TRUE( pMove != nullptr && pNav != nullptr );
    SW_EXPECT_FALSE( pMove->_stickDeadzone.has_value() );
    SW_REQUIRE_TRUE( pNav->_stickDeadzone.has_value() );
    SW_EXPECT_NEAR( 0.35f, *pNav->_stickDeadzone, 0.0001f );

    const sw::string      saved = saveText( map, sw::test::makeScratchPath( "stickdeadzone_saved.xml" ) );
    const sw::string_view key   = "deadzone=";
    const size_t          first = saved.find( key );
    SW_EXPECT_TRUE( first != sw::string::npos && first == saved.rfind( key ) ); // 적은 Nav 한 곳만
}

/**
 * @brief [InputMapXMLTest] 모르는 키 이름 · 모르는 속성 · 모르는 원소는 읽기를 실패로 돌린다(조용히 버리지 않는다)
 */
SW_TEST_CASE( InputMapXMLTest, RejectsUnknownNamesAndProperties )
{
    SW_EXPECT_LOG( "InputMapXML.BindingRejected" );
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "InputRemapSerializer.UserBindingsInvalidAttribute" );
    const sw::AbsolutePath brokenBinds   = sw::test::makeScratchPath( "brokenbinds.xml" );
    const sw::AbsolutePath brokenElement = sw::test::makeScratchPath( "brokenelement.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( brokenBinds, "<UserBindings><action name=\"Jump\">"
                                                           "<bind source=\"Key\" code=\"NoSuchKey\" layer=\"Gameplay\"/>"
                                                           "<bind source=\"Key\" code=\"Space\" layer=\"Gameplay\" colour=\"red\"/>"
                                                           "</action></UserBindings>" )
                         .has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( brokenElement, "<UserBindings><action name=\"Jump\"><wiggle/></action></UserBindings>" ).has_value() );
    sw::InputMap map;
    map.bind( sw::hashed_string( "Jump" ), sw::Key::Space, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );
    SW_EXPECT_FALSE( sw::InputRemapSerializer::load( map, brokenBinds ) );
    SW_EXPECT_FALSE( sw::InputRemapSerializer::load( map, brokenElement ) );
    SW_EXPECT_FALSE( map.isActionRemapped( sw::hashed_string( "Jump" ) ) );
}

/**
 * @brief [InputMapXMLTest] 읽기가 실패하면 앞에서 읽은 성한 액션도 맵에 입히지 않는다
 * @details 변이: 액션마다 바로 대상 맵에 입히면 `Jump` 단언이 진다(읽기는 실패했는데 키 하나만 바뀐 맵).
 */
SW_TEST_CASE( InputMapXMLTest, FailedLoadLeavesTheMapUnchanged )
{
    SW_EXPECT_LOG( "InputMapXML.BindingRejected" );
    SW_EXPECT_LOG( "InputRemapSerializer.UserBindingsInvalidAttribute" );
    const sw::AbsolutePath path = sw::test::makeScratchPath( "partialload.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "<UserBindings>"
                                                    "<action name=\"Jump\"><bind source=\"Key\" code=\"A\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Broken\"><bind source=\"Key\" code=\"NoSuchKey\" layer=\"Gameplay\"/></action>"
                                                    "</UserBindings>" )
                         .has_value() );
    const sw::hashed_string jump( "Jump" );
    sw::InputMap            map;
    map.bind( jump, sw::Key::Space, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );

    SW_EXPECT_FALSE( sw::InputRemapSerializer::load( map, path ) );
    SW_EXPECT_TRUE( map.getBinding( jump, 0 )->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::Space ) );
    SW_EXPECT_FALSE( map.hasAction( sw::hashed_string( "Broken" ) ) );
}

/**
 * @brief [InputMapXMLTest] 가운데 바인딩을 지워도 남은 바인딩의 기본 짝이 맞는다(바인딩 · 기본 · 상태가 한 항목이다)
 * @details 변이: 기본 목록을 따로 두고 지우기를 빠뜨리면 1 번의 기본이 지운 J 를 가리킨다.
 */
SW_TEST_CASE( InputMapXMLTest, RemoveBindingKeepsDefaultsPaired )
{
    const sw::hashed_string jump( "Jump" );
    const sw::hashed_string layer( "Gameplay" );
    sw::InputMap            map;
    map.bind( jump, sw::Key::Space, sw::ActionTrigger::Pressed, layer );
    map.bind( jump, sw::Key::J, sw::ActionTrigger::Pressed, layer );
    map.bind( jump, sw::Key::K, sw::ActionTrigger::Pressed, layer );
    SW_REQUIRE_TRUE( map.removeBinding( jump, 1 ) );
    SW_REQUIRE_TRUE( map.getBindingCount( jump ) == uint32{ 2 } );
    SW_EXPECT_TRUE( map.getDefaultBinding( jump, 1 )->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::K ) );
    SW_EXPECT_FALSE( map.isActionRemapped( jump ) );
}

/**
 * @brief [InputMapXMLTest] 키보드 키만 적는 종류(조합 키)에 패드 버튼을 다시 묶지 않는다. 묶으면 저장이 엉뚱한 키로 바뀐다
 */
SW_TEST_CASE( InputMapXMLTest, RebindRejectsSlotTheKindCannotHold )
{
    SW_EXPECT_LOG( "InputMap.RebindSlotWrongDevice" );
    const sw::hashed_string reload( "Reload" );
    sw::InputMap            map;
    map.bindChord( reload, sw::Key::LeftControl, sw::Key::R, sw::ActionTrigger::Pressed, sw::hashed_string( "Debug" ) );
    SW_EXPECT_FALSE( map.rebindSlot( reload, sw::InputKey::fromGamepadButton( sw::GamepadButton::A, 0 ) ) );
    SW_EXPECT_FALSE( map.isActionRemapped( reload ) );
}

/**
 * @brief [InputMapXMLTest] 형식이 키 이름으로만 적는 슬롯에 다른 장치가 들어 있으면 쓰기가 실패한다(Key 로 캐스트해 엉뚱한 키를 적지 않는다)
 * @details 변이: writeBinding 의 장치 검사를 빼면 `<chord>` 가 패드 버튼 번호를 키로 적고 true 를 돌려준다.
 */
SW_TEST_CASE( InputMapXMLTest, WriteRejectsSlotTheElementCannotName )
{
    SW_EXPECT_LOG( "InputMapXML.BindingSlotNotWritable" );
    sw::ActionBinding chord;
    chord._layer      = sw::hashed_string( "Debug" );
    chord._kind       = sw::BindingKind::Chord;
    chord._arrSlot[0] = sw::InputKey::fromKey( sw::Key::LeftControl );
    chord._arrSlot[1] = sw::InputKey::fromGamepadButton( sw::GamepadButton::A, 0 );
    sw::vector<sw::ActionBinding> listBinding;
    listBinding.push_back( chord );

    sw::XMLDocument   doc;
    const sw::XMLNode root = doc.appendRoot( "UserBindings" );
    SW_EXPECT_FALSE( sw::InputMapXML::writeActionElement( root, "action", sw::hashed_string( "Reload" ), sw::InputActionValueType::Boolean, listBinding ) );
}

SW_TEST_FILE_END()
