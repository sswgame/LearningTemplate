// InputMapXML · InputRemapSerializer — 바인딩 원소 스키마(InputMapParams.h)의 종류마다 왕복, 사용자 바인딩(기본에서 바뀐 액션만)의 저장 · 읽기 · 거절(nogpu).
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputMapParams.h"
#include "Engine/Platform/Input/Map/InputRemapSerializer.h"
#include "Engine/Platform/Input/RawInputEvent.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInputMapXML )

namespace
{
    /** @brief 형식이 담는 바인딩 종류를 모두 가진 맵을 만듭니다. */
    void fillEveryBindingType( sw::InputMap& map )
    {
        using namespace sw;
        map.editDef()->bind( hashed_string( "Jump" ), Key::Space, ActionTrigger::Pressed, hashed_string( "Gameplay" ) );
        map.editDef()->bind( hashed_string( "Fire" ), InputKey::fromGamepadButton( GamepadButton::RightShoulder, 1 ), ActionTrigger::HoldThreshold, hashed_string( "Gameplay" ) );
        (void)map.editDef()->setBindingTriggerTime( hashed_string( "Fire" ), 0, Duration::fromSeconds( 0.4 ) );
        map.editDef()->bindShortcut( hashed_string( "Save" ), Key::S, ModifierKey::Ctrl | ModifierKey::Shift, ActionTrigger::Pressed, hashed_string( "Editor" ) );
        map.editDef()->bindAxis1DComposite( hashed_string( "Zoom" ), InputKey::fromKey( Key::Q ), InputKey::fromKey( Key::E ), hashed_string( "Gameplay" ), ActionTrigger::Down );
        map.editDef()->bindVector2D( hashed_string( "Move" ), Key::W, Key::S, Key::A, Key::D, 0.1f, hashed_string( "Gameplay" ) );
        map.editDef()->bindGamepadStick2D( hashed_string( "Look" ), GamepadStick::Right, 0.2f, hashed_string( "Gameplay" ), 1, 0.9f, 2.0f, float2{ 1.0f, -1.0f }, true, GamepadStickAxis::Y );
        map.editDef()->bindChord( hashed_string( "Reload" ), Key::LeftControl, Key::R, ActionTrigger::Pressed, hashed_string( "Debug" ) );
        map.editDef()->bindMouseDelta( hashed_string( "Aim" ), 0.5f, hashed_string( "Gameplay" ) );
        map.editDef()->bindMouseWheel( hashed_string( "Scroll" ), 2.0f, hashed_string( "Gameplay" ) );
        map.editDef()->bindAnyKey( hashed_string( "Start" ), hashed_string( "Title" ) );
        map.editDef()->bind( hashed_string( "GyroHoldTest" ), InputKey::fromTouch( 1 ), ActionTrigger::Down, hashed_string( "Gameplay" ) );
        map.editDef()->bindGamepadGyro( hashed_string( "GyroLook" ), 7.5f, 1.5f, hashed_string( "GyroHoldTest" ), hashed_string( "Gameplay" ), 1 );
    }

    /** @brief 맵의 모든 액션을 `<action>` 원소로 쓴 글입니다. */
    sw::string writeEveryAction( const sw::InputMapDef& def )
    {
        sw::XMLDocument   doc;
        const sw::XMLNode root = doc.appendRoot( "UserBindings" );
        for ( const sw::hashed_string& action : def.getActionNames() )
        {
            SW_EXPECT_TRUE( sw::InputMapXML::writeAction( root, def, action ) );
        }
        return doc.saveToString();
    }

    /** @brief 맵을 사용자 바인딩 파일로 쓰고 그 글을 돌려줍니다. */
    sw::string saveText( const sw::InputMap& map, const sw::AbsolutePath& path )
    {
        sw::string text;
        SW_EXPECT_TRUE( sw::InputRemapSerializer::save( map.getDef(), path ) && sw::FileUtil::readTextFile( path, text ).has_value() );
        return text;
    }

    /** @brief 칸 묶음 @p source 의 trigger 칸 @p pTrigger 가 값 복사(바이너리로 쓰고 되읽는다)와 글 왕복 뒤에도 같은지 봅니다. 필수 칸은 부르는 쪽이 채운다. */
    template <typename TParams>
    void expectTriggerRoundTrip( const TParams& source, sw::optional<sw::ActionTrigger> TParams::* pTrigger )
    {
        TParams copied;
        SW_EXPECT_TRUE( sw::PropertySerializer::copyAuthoredProperties( *TParams::StaticType(), sw::ObjectAddress{ &source }, sw::MutableObjectAddress{ &copied } ) );
        SW_EXPECT_TRUE( copied.*pTrigger == source.*pTrigger );

        sw::XMLDocument   doc;
        const sw::XMLNode node = doc.appendRoot( "element" );
        sw::XMLFields::writeProperties( node, source );
        sw::ValidationContext                 context( "trigger round trip" );
        const sw::PropertyReadResult<TParams> reread = sw::XMLFields::readProperties<TParams>( node, context );
        SW_EXPECT_TRUE_MSG( reread._bValid, context.joinMessages().c_str() );
        SW_EXPECT_TRUE( reread._value.*pTrigger == source.*pTrigger );
    }
} // namespace

/**
 * @brief [InputMapXMLTest] 종류 표의 줄이 종류와 맞는다 — 원소 이름은 그 종류로 돌아오고(단축키는 `bind` 라 단일 슬롯), 리바인드 슬롯은 충돌 슬롯 안이다
 * @details 변이: 종류 표(`ActionBinding.cpp` 의 `BindingTypes::TypeInfo` 줄)의 칸이 밀리면(이름 · 슬롯 수 · 장치) 아래 값이 달라진다.
 */
SW_TEST_CASE( InputMapXMLTest, BindingTypeTableRowsMatchTypes )
{
    using namespace sw;
    for ( const BindingType type : EnumRange<BindingType>{} )
    {
        const string_view name{ BindingTypes::toName( type ) };
        SW_EXPECT_FALSE( name.empty() );
        const optional<BindingType> parsed       = BindingTypes::fromName( name );
        const bool                  bSharedName  = type == BindingType::Shortcut && parsed == BindingType::SingleSlot;
        const bool                  bNameMatches = parsed == type || bSharedName;
        SW_EXPECT_TRUE( bNameMatches );
        const optional<uint32> rebindSlot = BindingTypes::findRebindSlotIndex( type );
        SW_EXPECT_TRUE( rebindSlot.has_value() == false || *rebindSlot < BindingTypes::getConflictSlotCount( type ) );
    }
    SW_EXPECT_EQUAL( uint32( 4 ), BindingTypes::getConflictSlotCount( BindingType::Vector2DComposite ) );
    SW_EXPECT_TRUE( BindingTypes::findRebindSlotIndex( BindingType::Chord ) == optional<uint32>{ 1u } ); // 방아쇠 슬롯
    SW_EXPECT_TRUE( BindingTypes::isRelative( BindingType::MouseWheel1D ) );
    SW_EXPECT_FALSE( BindingTypes::isRelative( BindingType::GamepadStick2D ) );
    SW_EXPECT_FALSE( BindingTypes::canHoldSlot( BindingType::Chord, InputKey::fromGamepadButton( GamepadButton::RightShoulder, 0 ) ) );
    SW_EXPECT_TRUE( BindingTypes::canHoldSlot( BindingType::SingleSlot, InputKey::fromGamepadButton( GamepadButton::RightShoulder, 0 ) ) );
}

/**
 * @brief [InputMapXMLTest] 종류마다의 바인딩 원소가 같은 글로 왕복한다 — 장치 · 수정 키 · 스틱 칸 · 공통 칸(발화 시간)
 */
SW_TEST_CASE( InputMapXMLTest, ActionElementRoundTripEveryType )
{
    sw::InputMap map;
    fillEveryBindingType( map );
    const sw::string first = writeEveryAction( map.getDef() );

    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( first, "first" ) );
    sw::ValidationContext context( "first" );
    bool                  bValid = true;
    sw::InputMapDef       reread;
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
    SW_EXPECT_TRUE( pSave->_type == sw::BindingType::Shortcut && pSave->_modifierMask == ( sw::ModifierKey::Ctrl | sw::ModifierKey::Shift ) );
    SW_EXPECT_EQUAL( first, writeEveryAction( reread ) );
}

/**
 * @brief [InputMapXMLTest] trigger 를 적지 않은 액션 · 바인딩 칸은 비어 있고, 빈 채로도 적은 채로도 값 복사와 글로 왕복한다
 * @details 변이: 칸이 "적지 않음" 을 끝 표식(`ActionTrigger::Count`)으로 들면 바이너리 읽기가 그 값을 거절해 빈 칸의 값 복사가 진다(`ValueSerializer` 의 열거 읽기).
 */
SW_TEST_CASE( InputMapXMLTest, UnwrittenTriggerRoundTripsEmpty )
{
    using namespace sw;
    InputMapActionParams action;
    action._name = hashed_string( "Jump" );
    InputMapBindParams bind;
    bind._code = "Space";
    InputMapAxis1DParams axis;
    axis._negative = "Q";
    axis._positive = "E";
    InputMapChordParams chord;
    chord._modifier = Key::LeftControl;
    chord._trigger  = Key::R;
    SW_EXPECT_FALSE( action._trigger.has_value() || bind._trigger.has_value() || axis._trigger.has_value() || chord._triggerMode.has_value() );
    expectTriggerRoundTrip( action, &InputMapActionParams::_trigger );
    expectTriggerRoundTrip( bind, &InputMapBindParams::_trigger );
    expectTriggerRoundTrip( axis, &InputMapAxis1DParams::_trigger );
    expectTriggerRoundTrip( chord, &InputMapChordParams::_triggerMode );

    action._trigger    = ActionTrigger::Tap;
    bind._trigger      = ActionTrigger::Released;
    axis._trigger      = ActionTrigger::Pulse;
    chord._triggerMode = ActionTrigger::HoldThreshold;
    expectTriggerRoundTrip( action, &InputMapActionParams::_trigger );
    expectTriggerRoundTrip( bind, &InputMapBindParams::_trigger );
    expectTriggerRoundTrip( axis, &InputMapAxis1DParams::_trigger );
    expectTriggerRoundTrip( chord, &InputMapChordParams::_triggerMode );
}

/**
 * @brief [InputMapXMLTest] 바인딩의 trigger 는 바인딩 → 액션 → 종류 기본값(단일 키 · 조합은 Pressed, 축 합성은 Down) 차례로 정해진다
 * @details 변이: 빈 칸을 값으로 읽으면(끝 표식을 그대로 넘기면) 적지 않은 바인딩이 종류 기본값을 받지 못한다.
 */
SW_TEST_CASE( InputMapXMLTest, UnwrittenTriggerFallsBackToActionThenType )
{
    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( "<UserBindings>"
                                "<action name=\"Plain\" layer=\"Gameplay\"><bind source=\"Keyboard\" code=\"Space\"/></action>"
                                "<action name=\"Slide\" layer=\"Gameplay\"><axis1d negative=\"Q\" positive=\"E\"/></action>"
                                "<action name=\"Tapped\" layer=\"Gameplay\" trigger=\"Tap\"><bind source=\"Keyboard\" code=\"J\"/><bind source=\"Keyboard\" code=\"K\" trigger=\"Released\"/></action>"
                                "</UserBindings>",
                                "trigger fallback" ) );
    sw::ValidationContext context( "trigger fallback" );
    bool                  bValid = true;
    sw::InputMapDef       map;
    for ( const sw::XMLNode actionNode : doc.getRoot( "UserBindings" ).children( "action" ) )
    {
        sw::InputMapXML::readAction( map, actionNode, sw::hashed_string{}, context, bValid );
    }
    SW_REQUIRE_TRUE( context.report() && bValid );
    const sw::hashed_string plain( "Plain" );
    const sw::hashed_string slide( "Slide" );
    const sw::hashed_string tapped( "Tapped" );
    const bool              bAllRead = map.getBindingCount( plain ) == uint32{ 1 } && map.getBindingCount( slide ) == uint32{ 1 } && map.getBindingCount( tapped ) == uint32{ 2 };
    SW_REQUIRE_TRUE( bAllRead );
    SW_EXPECT_TRUE( map.getBinding( plain, 0 )->_trigger == sw::ActionTrigger::Pressed );
    SW_EXPECT_TRUE( map.getBinding( slide, 0 )->_trigger == sw::ActionTrigger::Down );
    SW_EXPECT_TRUE( map.getBinding( tapped, 0 )->_trigger == sw::ActionTrigger::Tap );
    SW_EXPECT_TRUE( map.getBinding( tapped, 1 )->_trigger == sw::ActionTrigger::Released );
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
    fillEveryBindingType( map );
    SW_REQUIRE_TRUE( map.rebindSlot( jump, sw::InputKey::fromKey( sw::Key::J ) ) );
    SW_REQUIRE_TRUE( map.rebindSlot( reload, sw::InputKey::fromKey( sw::Key::T ) ) ); // 조합 키는 방아쇠만 바뀐다
    SW_EXPECT_TRUE( map.getDef().isActionRemapped( jump ) && map.getDef().isActionRemapped( reload ) );
    SW_EXPECT_FALSE( map.getDef().isActionRemapped( sw::hashed_string( "Move" ) ) );

    const sw::string first = saveText( map, sw::test::TestRunner::makeScratchPath( "remapped.xml" ) );
    SW_EXPECT_TRUE( first.find( "\"Jump\"" ) != sw::string::npos && first.find( "\"Reload\"" ) != sw::string::npos );
    SW_EXPECT_TRUE( first.find( "\"Move\"" ) == sw::string::npos );

    sw::InputMap reread;
    fillEveryBindingType( reread );
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::load( reread, sw::test::TestRunner::makeScratchPath( "remapped.xml" ) ) );
    const sw::ActionBinding* pJump    = reread.getDef().getBinding( jump, 0 );
    const sw::ActionBinding* pDefault = reread.getDef().getDefaultBinding( jump, 0 );
    SW_REQUIRE_TRUE( pJump != nullptr && pDefault != nullptr );
    SW_EXPECT_TRUE( pJump->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::J ) );
    SW_EXPECT_TRUE( pDefault->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::Space ) );
    SW_EXPECT_EQUAL( first, saveText( reread, sw::test::TestRunner::makeScratchPath( "remapped_again.xml" ) ) );

    SW_EXPECT_TRUE( reread.editDef()->resetActionToDefault( jump ) );
    SW_EXPECT_TRUE( reread.getDef().getBinding( jump, 0 )->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::Space ) );
    SW_EXPECT_FALSE( reread.getDef().isActionRemapped( jump ) );
}

/**
 * @brief [InputMapXMLTest] 바꾼 것이 없으면 저장이 파일을 지우고, 파일이 없는 읽기는 성공이다(재배치하지 않은 플레이어)
 */
SW_TEST_CASE( InputMapXMLTest, SaveWithoutRemapRemovesTheFile )
{
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "noremap.xml" );
    sw::InputMap           map;
    fillEveryBindingType( map );
    SW_REQUIRE_TRUE( map.rebindSlot( sw::hashed_string( "Jump" ), sw::InputKey::fromKey( sw::Key::J ) ) );
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::save( map.getDef(), path ) );
    SW_EXPECT_TRUE( sw::FileUtil::exists( path ) );

    map.editDef()->resetAllBindingsToDefault();
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::save( map.getDef(), path ) );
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
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "stale.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "<UserBindings>"
                                                    "<action name=\"Ghost\"><bind source=\"Keyboard\" code=\"G\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Jump\"><bind source=\"Keyboard\" code=\"J\" layer=\"Gameplay\"/><bind source=\"Keyboard\" code=\"K\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Fire\"><bind source=\"Keyboard\" code=\"B\" layer=\"Nowhere\"/></action>"
                                                    "<action name=\"Save\"><bind source=\"Keyboard\" code=\"S\" modifier=\"Ctrl+Alt\" layer=\"Editor\"/></action>"
                                                    "</UserBindings>" )
                         .has_value() );
    const sw::hashed_string jump( "Jump" );
    const sw::hashed_string fire( "Fire" );
    const sw::hashed_string save( "Save" );
    sw::InputMap            map;
    map.editDef()->bind( jump, sw::Key::Space, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );
    map.editDef()->bind( fire, sw::Key::F, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );
    map.editDef()->bindShortcut( save, sw::Key::S, sw::ModifierKey::Ctrl, sw::ActionTrigger::Pressed, sw::hashed_string( "Editor" ) );

    SW_REQUIRE_TRUE( sw::InputRemapSerializer::load( map, path ) );
    SW_EXPECT_FALSE( map.getDef().hasAction( sw::hashed_string( "Ghost" ) ) );
    SW_EXPECT_FALSE( map.getDef().isActionRemapped( jump ) || map.getDef().isActionRemapped( fire ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, map.getDef().getBindingCount( jump ) );
    const sw::ActionBinding* pSave = map.getDef().getBinding( save, 0 );
    SW_REQUIRE_TRUE( pSave != nullptr );
    SW_EXPECT_TRUE( pSave->_modifierMask == ( sw::ModifierKey::Ctrl | sw::ModifierKey::Alt ) );
}

/**
 * @brief [InputMapXMLTest] 데드존을 적지 않은 스틱은 비운 채 읽고 비운 채 쓴다(엔진 입력 설정 `_stickDeadzone` 을 따른다). 적은 값은 그대로 남는다
 * @details 변이: 읽기가 빈 칸을 숫자로 채우면 첫 단언이, 저장이 값을 적으면 마지막 단언이 진다. 그러면 설정을 바꿔도 저장했던 맵은 옛 값을 쥔다.
 */
SW_TEST_CASE( InputMapXMLTest, StickWithoutDeadzoneFollowsEngineSetting )
{
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "stickdeadzone.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "<UserBindings>"
                                                    "<action name=\"Move\"><stick stick=\"Left\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Nav\"><stick stick=\"Right\" deadzone=\"0.35\" layer=\"Gameplay\"/></action>"
                                                    "</UserBindings>" )
                         .has_value() );
    sw::InputMap map;
    map.editDef()->bindGamepadStick2D( sw::hashed_string( "Move" ), sw::GamepadStick::Left, 0.5f, sw::hashed_string( "Gameplay" ) );
    map.editDef()->bindGamepadStick2D( sw::hashed_string( "Nav" ), sw::GamepadStick::Right, 0.5f, sw::hashed_string( "Gameplay" ) );
    SW_REQUIRE_TRUE( sw::InputRemapSerializer::load( map, path ) );
    const sw::ActionBinding* pMove = map.getDef().getBinding( sw::hashed_string( "Move" ), 0 );
    const sw::ActionBinding* pNav  = map.getDef().getBinding( sw::hashed_string( "Nav" ), 0 );
    SW_REQUIRE_TRUE( pMove != nullptr && pNav != nullptr );
    SW_EXPECT_FALSE( pMove->_stickDeadzone.has_value() );
    SW_REQUIRE_TRUE( pNav->_stickDeadzone.has_value() );
    SW_EXPECT_NEAR( 0.35f, *pNav->_stickDeadzone, 0.0001f );

    const sw::string      saved = saveText( map, sw::test::TestRunner::makeScratchPath( "stickdeadzone_saved.xml" ) );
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
    const sw::AbsolutePath brokenBinds   = sw::test::TestRunner::makeScratchPath( "brokenbinds.xml" );
    const sw::AbsolutePath brokenElement = sw::test::TestRunner::makeScratchPath( "brokenelement.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( brokenBinds, "<UserBindings><action name=\"Jump\">"
                                                           "<bind source=\"Keyboard\" code=\"NoSuchKey\" layer=\"Gameplay\"/>"
                                                           "<bind source=\"Keyboard\" code=\"Space\" layer=\"Gameplay\" colour=\"red\"/>"
                                                           "</action></UserBindings>" )
                         .has_value() );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( brokenElement, "<UserBindings><action name=\"Jump\"><wiggle/></action></UserBindings>" ).has_value() );
    sw::InputMap map;
    map.editDef()->bind( sw::hashed_string( "Jump" ), sw::Key::Space, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );
    SW_EXPECT_FALSE( sw::InputRemapSerializer::load( map, brokenBinds ) );
    SW_EXPECT_FALSE( sw::InputRemapSerializer::load( map, brokenElement ) );
    SW_EXPECT_FALSE( map.getDef().isActionRemapped( sw::hashed_string( "Jump" ) ) );
}

/**
 * @brief [InputMapXMLTest] 한 파일이 같은 액션을 두 번 적으면 읽기 오류다
 * @details 변이: 겹침 검사를 앞 파일과의 비교에만 두면 두 원소의 바인딩이 한 액션에 섞인 채 읽기가 성공한다.
 */
SW_TEST_CASE( InputMapXMLTest, RejectsTheSameActionTwice )
{
    SW_EXPECT_LOG( "InputMap.InputMapDefinesActionMap" );
    SW_EXPECT_LOG( "InputRemapSerializer.UserBindingsInvalidAttribute" );
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "repeatedaction.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "<UserBindings>"
                                                    "<action name=\"Jump\"><bind source=\"Keyboard\" code=\"A\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Jump\"><bind source=\"Keyboard\" code=\"B\" layer=\"Gameplay\"/></action>"
                                                    "</UserBindings>" )
                         .has_value() );
    const sw::hashed_string jump( "Jump" );
    sw::InputMap            map;
    map.editDef()->bind( jump, sw::Key::Space, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );
    SW_EXPECT_FALSE( sw::InputRemapSerializer::load( map, path ) );
    SW_EXPECT_FALSE( map.getDef().isActionRemapped( jump ) );
}

/**
 * @brief [InputMapXMLTest] 읽기가 실패하면 앞에서 읽은 성한 액션도 맵에 입히지 않는다
 * @details 변이: 액션마다 바로 대상 맵에 입히면 `Jump` 단언이 진다(읽기는 실패했는데 키 하나만 바뀐 맵).
 */
SW_TEST_CASE( InputMapXMLTest, FailedLoadLeavesTheMapUnchanged )
{
    SW_EXPECT_LOG( "InputMapXML.BindingRejected" );
    SW_EXPECT_LOG( "InputRemapSerializer.UserBindingsInvalidAttribute" );
    const sw::AbsolutePath path = sw::test::TestRunner::makeScratchPath( "partialload.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "<UserBindings>"
                                                    "<action name=\"Jump\"><bind source=\"Keyboard\" code=\"A\" layer=\"Gameplay\"/></action>"
                                                    "<action name=\"Broken\"><bind source=\"Keyboard\" code=\"NoSuchKey\" layer=\"Gameplay\"/></action>"
                                                    "</UserBindings>" )
                         .has_value() );
    const sw::hashed_string jump( "Jump" );
    sw::InputMap            map;
    map.editDef()->bind( jump, sw::Key::Space, sw::ActionTrigger::Pressed, sw::hashed_string( "Gameplay" ) );

    SW_EXPECT_FALSE( sw::InputRemapSerializer::load( map, path ) );
    SW_EXPECT_TRUE( map.getDef().getBinding( jump, 0 )->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::Space ) );
    SW_EXPECT_FALSE( map.getDef().hasAction( sw::hashed_string( "Broken" ) ) );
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
    map.editDef()->bind( jump, sw::Key::Space, sw::ActionTrigger::Pressed, layer );
    map.editDef()->bind( jump, sw::Key::J, sw::ActionTrigger::Pressed, layer );
    map.editDef()->bind( jump, sw::Key::K, sw::ActionTrigger::Pressed, layer );
    SW_REQUIRE_TRUE( map.editDef()->removeBinding( jump, 1 ) );
    SW_REQUIRE_TRUE( map.getDef().getBindingCount( jump ) == uint32{ 2 } );
    SW_EXPECT_TRUE( map.getDef().getDefaultBinding( jump, 1 )->_arrSlot[0] == sw::InputKey::fromKey( sw::Key::K ) );
    SW_EXPECT_FALSE( map.getDef().isActionRemapped( jump ) );
}

/**
 * @brief [InputMapXMLTest] 바인딩 이름은 파일에 적은 차례 · 지우기 · 재배치와 관계없이 같은 바인딩을 가리킨다(설정의 키 바인딩이 이 이름을 쓴다). 재배치해 저장한 글도 이름을 적는다
 * @details 변이: 이름 대신 번호로 찾으면 차례를 뒤집은 맵과 앞을 지운 맵이 패드 버튼을 준다.
 */
SW_TEST_CASE( InputMapXMLTest, BindingNameSurvivesReorderAndRemove )
{
    using namespace sw;
    const hashed_string jump( "Jump" );
    const hashed_string primary( "Primary" );
    const char* const   kArrText[] = {
        "<InputMap><action name=\"Jump\" layer=\"Gameplay\"><bind name=\"Primary\" source=\"Keyboard\" code=\"Space\"/><bind source=\"Gamepad\" code=\"A\"/></action></InputMap>",
        "<InputMap><action name=\"Jump\" layer=\"Gameplay\"><bind source=\"Gamepad\" code=\"A\"/><bind name=\"Primary\" source=\"Keyboard\" code=\"Space\"/></action></InputMap>",
    };
    for ( const char* pText : kArrText )
    {
        InputMap map;
        SW_REQUIRE_TRUE( map.loadFromDetachedText( pText, "named.input.xml" ) );
        InputKey slot;
        SW_REQUIRE_TRUE( map.getDef().tryGetDefaultRebindSlot( jump, primary, slot ) );
        SW_EXPECT_TRUE( slot == InputKey::fromKey( Key::Space ) );

        const optional<uint32> bindIndex = map.getDef().findBindingIndex( jump, primary );
        SW_REQUIRE_TRUE( bindIndex.has_value() );
        SW_REQUIRE_TRUE( map.rebindSlot( jump, InputKey::fromKey( Key::J ), *bindIndex ) );
        SW_EXPECT_TRUE( saveText( map, test::TestRunner::makeScratchPath( "named_remap.xml" ) ).find( "\"Primary\"" ) != string::npos );
        SW_REQUIRE_TRUE( map.editDef()->removeBinding( jump, 1u - *bindIndex ) );
        SW_EXPECT_TRUE( map.getDef().findBindingIndex( jump, primary ) == optional<uint32>{ 0u } );
        SW_REQUIRE_TRUE( map.editDef()->removeBinding( jump, 0 ) );
        SW_EXPECT_FALSE( map.getDef().findBindingIndex( jump, primary ).has_value() ); // 지운 바인딩의 자리를 다른 바인딩이 물려받지 않는다
    }
}

/**
 * @brief [InputMapXMLTest] 한 액션이 같은 이름을 두 바인딩에 적으면 읽기가 실패한다. 어느 쪽인지가 차례로 정해지지 않게
 */
SW_TEST_CASE( InputMapXMLTest, RejectsRepeatedBindingName )
{
    SW_EXPECT_LOG( "InputMapXML.BindingNameRepeated" );
    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( "<UserBindings><action name=\"Jump\" layer=\"Gameplay\">"
                                "<bind name=\"Primary\" source=\"Keyboard\" code=\"Space\"/><bind name=\"Primary\" source=\"Keyboard\" code=\"J\"/>"
                                "</action></UserBindings>",
                                "repeated name" ) );
    sw::ValidationContext context( "repeated name" );
    bool                  bValid = true;
    sw::InputMapDef       map;
    sw::InputMapXML::readAction( map, doc.getRoot( "UserBindings" ).findChild( "action" ), sw::hashed_string{}, context, bValid );
    (void)context.report();
    SW_EXPECT_FALSE( bValid );
}

/**
 * @brief [InputMapXMLTest] 키보드 키만 적는 종류(조합 키)에 패드 버튼을 다시 묶지 않는다. 묶으면 저장이 엉뚱한 키로 바뀐다
 */
SW_TEST_CASE( InputMapXMLTest, RebindRejectsSlotTheTypeCannotHold )
{
    SW_EXPECT_LOG( "InputMap.RebindSlotWrongDevice" );
    const sw::hashed_string reload( "Reload" );
    sw::InputMap            map;
    map.editDef()->bindChord( reload, sw::Key::LeftControl, sw::Key::R, sw::ActionTrigger::Pressed, sw::hashed_string( "Debug" ) );
    SW_EXPECT_FALSE( map.rebindSlot( reload, sw::InputKey::fromGamepadButton( sw::GamepadButton::A, 0 ) ) );
    SW_EXPECT_FALSE( map.getDef().isActionRemapped( reload ) );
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
    chord._type       = sw::BindingType::Chord;
    chord._arrSlot[0] = sw::InputKey::fromKey( sw::Key::LeftControl );
    chord._arrSlot[1] = sw::InputKey::fromGamepadButton( sw::GamepadButton::A, 0 );
    sw::vector<sw::ActionBinding> listBinding;
    listBinding.push_back( chord );

    sw::XMLDocument   doc;
    const sw::XMLNode root = doc.appendRoot( "UserBindings" );
    SW_EXPECT_FALSE( sw::InputMapXML::writeActionElement( root, "action", sw::hashed_string( "Reload" ), sw::InputActionValueType::Boolean, listBinding ) );
}

SW_TEST_FILE_END()
