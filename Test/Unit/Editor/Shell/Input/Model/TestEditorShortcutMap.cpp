/**
 * @file TestEditorShortcutMap.cpp
 * @brief 단축키 Model(`EditorShortcutMap`)의 발화 판정을 봅니다 — 포커스 패널 레이어의 명령이 같은 누름의 전역 명령보다 앞선다. ImGui · 에디터 없이 지역 입력 매니저로 돈다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"

#include "Engine/Platform/Input/InputSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEditorShortcutMap )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorShortcutMapTestAccess @brief `EditorShortcutMap` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorShortcutMapTestAccess
    {
        static constexpr const utf8* kFocusedPanelLayerField = "_focusedPanelLayer";

        static const hashed_string& getFocusedPanelLayer( const EditorShortcutMap& self ) { return test::ReflectedFieldRead::readReference<hashed_string>( self, kFocusedPanelLayerField ); }
    };

    struct EditorShortcutMapTestInternal
    {
        /** @brief 입력 액션 @p pAction 을 부르는 명령 @p pID 입니다. */
        static EditorCommandDesc makeCommand( const utf8* pID, const utf8* pAction )
        {
            EditorCommandDesc desc;
            desc._id          = pID;
            desc._inputAction = pAction;
            return desc;
        }

        /** @brief Delete 를 한 번 눌러 맵을 갱신하고, 판정한 명령 id 를 돌려줍니다. */
        static vector<string> pressDelete( InputSubsystem& input, EditorShortcutMap& shortcuts, const vector<EditorCommandDesc>& listCommand )
        {
            SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::Delete ) ) );
            input.beginFrame( RealSeconds{ 0.016f } );
            shortcuts.update( 0.016f );
            vector<string> listCommandID;
            shortcuts.collectTriggeredCommands( listCommand, listCommandID );
            input.endFrame();
            SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyUp( Key::Delete ) ) );
            input.beginFrame( RealSeconds{ 0.016f } );
            shortcuts.update( 0.016f );
            input.endFrame();
            return listCommandID;
        }
    };
} // namespace

/**
 * @brief [EditorShortcutMapTest] 같은 키가 전역과 포커스 패널 레이어에 있으면 패널 명령만, 패널이 포커스가 아니면 전역 명령만 판정한다
 */
SW_TEST_CASE( EditorShortcutMapTest, FocusedPanelCommandWinsOverGlobal )
{
    using Internal = EditorShortcutMapTestInternal;

    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );

    EditorShortcutMap                       shortcuts;
    InputMap&                               map = shortcuts.getInputMap();
    const hashed_string                     globalLayer{ EditorShortcutMap::kGlobalLayer };
    fixed_string<constant::buffer::kMax256> layerName;
    formatstring( layerName, "%#hierarchy", EditorShortcutMap::kPanelLayerPrefix );
    const hashed_string panelLayer{ layerName.c_str() };
    map.setInputSubsystem( &input );
    map.setKeyboardFocusIgnored( true );
    map.editDef()->registerLayer( globalLayer, 0, true );
    map.editDef()->registerLayer( panelLayer, 10, false );
    map.editDef()->createAction( hashed_string( "scene.delete" ) );
    map.editDef()->bind( hashed_string( "scene.delete" ), Key::Delete, ActionTrigger::Pressed, globalLayer );
    map.editDef()->createAction( hashed_string( "hierarchy.delete" ) );
    map.editDef()->bind( hashed_string( "hierarchy.delete" ), Key::Delete, ActionTrigger::Pressed, panelLayer );

    const vector<EditorCommandDesc> listCommand = { Internal::makeCommand( "cmd.globalDelete", "scene.delete" ), Internal::makeCommand( "cmd.panelDelete", "hierarchy.delete" ),
                                                    Internal::makeCommand( "cmd.noShortcut", "" ) };

    shortcuts.setFocusedPanel( "hierarchy" );
    SW_EXPECT_TRUE( EditorShortcutMapTestAccess::getFocusedPanelLayer( shortcuts ) == panelLayer );
    const vector<string> listFocused = Internal::pressDelete( input, shortcuts, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listFocused.size() );
    SW_EXPECT_TRUE( listFocused[0] == "cmd.panelDelete" );

    shortcuts.setFocusedPanel( "console" ); // 레이어가 없는 패널 — 패널 레이어를 모두 끈다
    SW_EXPECT_TRUE( EditorShortcutMapTestAccess::getFocusedPanelLayer( shortcuts ).empty() );
    const vector<string> listGlobal = Internal::pressDelete( input, shortcuts, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listGlobal.size() );
    SW_EXPECT_TRUE( listGlobal[0] == "cmd.globalDelete" );

    map.setInputSubsystem( nullptr );
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_CASE( EditorShortcutMapTest, ActionMismatchesNameTyposAndMissingCodeActions )
{
    // 명령의 액션도 코드 액션도 아닌 줄(오타)과, 입력 맵에 없는 코드 액션을 모은다 — 에디터가 명령 표를 맞출 때 오류로 낸다.
    const utf8* const     pFlyForward = EditorShortcutMap::getActionName( EditorInputAction::ViewportFlyForward );
    vector<hashed_string> listMapAction{ hashed_string( "cmd.undo" ), hashed_string( "cmd.undoo" ), hashed_string( pFlyForward ) };
    for ( uint32 slot = 0; slot < editorinput::kViewportBookmarkCount; ++slot )
    {
        listMapAction.push_back( hashed_string( EditorShortcutMap::getActionName( EditorShortcutMap::getViewportBookmarkAction( slot ) ) ) );
    }
    const vector<EditorCommandDesc> listCommand{ EditorShortcutMapTestInternal::makeCommand( "edit.undo", "cmd.undo" ) };

    vector<string> listUnknown;
    vector<string> listMissing;
    EditorShortcutMap::collectActionMismatches( listMapAction, listCommand, listUnknown, listMissing );
    SW_REQUIRE_TRUE( listUnknown.size() == 1 );
    SW_EXPECT_TRUE( listUnknown[0] == "cmd.undoo" );
    // 맵에 없는 코드 액션: 비행 앞으로와 북마크 가기 아홉을 뺀 전부
    SW_EXPECT_TRUE( listMissing.size() == editorinput::kActionCount - 1 - editorinput::kViewportBookmarkCount );
    SW_EXPECT_TRUE( VectorUtil::contains( listMissing, string{ pFlyForward } ) == false );
}

/**
 * @brief [EditorShortcutMapTest] 코드 액션은 열거자로 묻고 맵이 만들 때 intern 한 이름으로 읽는다 — 눌린 액션만 발화하고 북마크 칸은 제 이름을 읽는다
 */
SW_TEST_CASE( EditorShortcutMapTest, CodeActionReadsInternedName )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );

    EditorShortcutMap   shortcuts;
    InputMap&           map = shortcuts.getInputMap();
    const hashed_string globalLayer{ EditorShortcutMap::kGlobalLayer };
    map.setInputSubsystem( &input );
    map.setKeyboardFocusIgnored( true );
    map.editDef()->registerLayer( globalLayer, 0, true );
    const hashed_string setBookmark3{ EditorShortcutMap::getActionName( EditorShortcutMap::getViewportSetBookmarkAction( 2 ) ) };
    map.editDef()->createAction( setBookmark3 );
    map.editDef()->bind( setBookmark3, Key::Delete, ActionTrigger::Pressed, globalLayer );
    const hashed_string flyUp{ EditorShortcutMap::getActionName( EditorInputAction::ViewportFlyUp ) };
    map.editDef()->createAction( flyUp );
    map.editDef()->bind( flyUp, Key::Insert, ActionTrigger::Pressed, globalLayer );

    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::Delete ) ) );
    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::Insert ) ) );
    input.beginFrame( RealSeconds{ 0.016f } );
    shortcuts.update( 0.016f );
    SW_EXPECT_TRUE( shortcuts.wasActionTriggered( EditorInputAction::ViewportSetBookmark3 ) );
    SW_EXPECT_TRUE( shortcuts.isActionDown( EditorInputAction::ViewportFlyUp ) );
    SW_EXPECT_TRUE( shortcuts.wasActionTriggered( EditorInputAction::ViewportBookmark3 ) == false );
    SW_EXPECT_TRUE( shortcuts.isActionDown( EditorInputAction::ViewportFlyDown ) == false );
    input.endFrame();

    map.setInputSubsystem( nullptr );
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
