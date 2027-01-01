/**
 * @file TestEditorShortcutMap.cpp
 * @brief 단축키 Model(`EditorShortcutMap`)의 발화 판정과, 등록된 명령 · 코드 액션이 이름 · 설명을 갖고 기본 키가 겹치지 않는지 봅니다. ImGui · 에디터 없이 지역 입력 매니저로 돈다.
 */
#include "pch.h"

#include "Core/Container/EnumArray.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Input/Model/EditorShortcutMap.h"

#include "Engine/Platform/Input/InputSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/PropertyEditorMetadata.h"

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
        /** @brief 배치 · 기본 키가 @p info 인 명령 @p pID 입니다. */
        static EditorCommandDesc makeCommand( const utf8* pID, const EditorCommandInfo& info )
        {
            EditorCommandDesc desc;
            static_cast<EditorCommandInfo&>( desc ) = info;
            desc._id                                = pID;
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

    EditorShortcutMap   shortcuts;
    InputMap&           map = shortcuts.getInputMap();
    const hashed_string panelLayer{ EditorKeyScope::panel( editorpanel::kHierarchy ).getLayerName().c_str() };
    map.setInputSubsystem( &input );
    map.setKeyboardFocusIgnored( true );

    const vector<EditorCommandDesc> listCommand = {
        Internal::makeCommand( "test.globalDelete", EditorCommandInfo( "Test" ).withKey( Key::Delete ) ),
        Internal::makeCommand( "test.panelDelete", EditorCommandInfo( "Test" ).inScope( EditorKeyScope::panel( editorpanel::kHierarchy ) ).withKey( Key::Delete ) ),
        Internal::makeCommand( "test.noShortcut", EditorCommandInfo( "Test" ) ) };
    map.setDef( EditorShortcutMap::makeDefaultMapDef( listCommand ) );

    shortcuts.setFocusedPanel( editorpanel::kHierarchy.getView() );
    SW_EXPECT_TRUE( EditorShortcutMapTestAccess::getFocusedPanelLayer( shortcuts ) == panelLayer );
    const vector<string> listFocused = Internal::pressDelete( input, shortcuts, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listFocused.size() );
    SW_EXPECT_TRUE( listFocused[0] == "test.panelDelete" );

    shortcuts.setFocusedPanel( "history" ); // 제 키가 없는 패널 — 패널 레이어를 모두 끈다
    SW_EXPECT_TRUE( EditorShortcutMapTestAccess::getFocusedPanelLayer( shortcuts ).empty() );
    SW_EXPECT_TRUE( shortcuts.getRecentPanelLayer() == panelLayer ); // 단축키 창이 방금 쓰던 창을 맨 위에 보인다
    const vector<string> listGlobal = Internal::pressDelete( input, shortcuts, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listGlobal.size() );
    SW_EXPECT_TRUE( listGlobal[0] == "test.globalDelete" );

    map.setInputSubsystem( nullptr );
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [EditorShortcutMapTest] 노드 그래프 캔버스를 쓰면 방금 쓰던 범위가 그래프로 바뀌고, 제 키가 있는 패널로 옮기면 그 패널로 돌아간다
 */
SW_TEST_CASE( EditorShortcutMapTest, NodeGraphBecomesTheRecentScope )
{
    EditorShortcutMap   shortcuts;
    const hashed_string panelLayer{ EditorKeyScope::panel( editorpanel::kHierarchy ).getLayerName().c_str() };
    const hashed_string graphLayer{ EditorKeyScope::nodeGraph().getLayerName().c_str() };
    shortcuts.getInputMap().setDef( EditorShortcutMap::makeDefaultMapDef( {} ) ); // 계층 창 · 그래프의 코드 액션이 두 레이어를 만든다

    shortcuts.setFocusedPanel( editorpanel::kHierarchy.getView() );
    SW_EXPECT_TRUE( shortcuts.getRecentPanelLayer() == panelLayer );
    shortcuts.setFocusedPanel( "history" ); // 제 키가 없는 패널
    shortcuts.recordRecentScope( EditorKeyScope::nodeGraph() );
    SW_EXPECT_TRUE( shortcuts.getRecentPanelLayer() == graphLayer );
    shortcuts.setFocusedPanel( editorpanel::kHierarchy.getView() );
    SW_EXPECT_TRUE( shortcuts.getRecentPanelLayer() == panelLayer );
}

/**
 * @brief [EditorShortcutMapTest] 모드 범위의 키는 씬 뷰가 포커스이고 그 모드가 활성일 때만 켜지며, 같은 키의 씬 뷰 명령보다 앞선다
 * @details 음성 대조: 모드 레이어를 포커스와 상관없이 켜면 다른 창에서 누른 키가 붓을 바꾼다 — 마지막 기대가 진다.
 */
SW_TEST_CASE( EditorShortcutMapTest, ToolModeCommandWinsOnlyWhileTheSceneViewIsFocused )
{
    using Internal = EditorShortcutMapTestInternal;

    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );

    EditorShortcutMap shortcuts;
    InputMap&         map = shortcuts.getInputMap();
    map.setInputSubsystem( &input );
    map.setKeyboardFocusIgnored( true );

    const vector<EditorCommandDesc> listCommand = {
        Internal::makeCommand( "test.globalDelete", EditorCommandInfo( "Test" ).withKey( Key::Delete ) ),
        Internal::makeCommand( "test.sceneDelete", EditorCommandInfo( "Test" ).inScope( EditorKeyScope::panel( editorpanel::kSceneView ) ).withKey( Key::Delete ) ),
        Internal::makeCommand( "test.modeDelete", EditorCommandInfo( "Test" ).inScope( EditorKeyScope::mode( "test.mode" ) ).withKey( Key::Delete ) ) };
    map.setDef( EditorShortcutMap::makeDefaultMapDef( listCommand ) );

    shortcuts.setFocusedPanel( editorpanel::kSceneView.getView() );
    shortcuts.setToolMode( "test.mode" );
    const vector<string> listInMode = Internal::pressDelete( input, shortcuts, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listInMode.size() );
    SW_EXPECT_TRUE( listInMode[0] == "test.modeDelete" );

    shortcuts.setToolMode( "test.otherMode" ); // 제 키가 없는 모드
    SW_EXPECT_TRUE( shortcuts.getToolModeLayer().empty() );
    const vector<string> listOtherMode = Internal::pressDelete( input, shortcuts, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listOtherMode.size() );
    SW_EXPECT_TRUE( listOtherMode[0] == "test.sceneDelete" );

    shortcuts.setToolMode( "test.mode" );
    shortcuts.setFocusedPanel( "history" ); // 모드는 켜 둔 채 다른 창으로 옮겼다
    SW_EXPECT_TRUE( shortcuts.getToolModeLayer().empty() );
    const vector<string> listElsewhere = Internal::pressDelete( input, shortcuts, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listElsewhere.size() );
    SW_EXPECT_TRUE( listElsewhere[0] == "test.globalDelete" );

    map.setInputSubsystem( nullptr );
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [EditorShortcutMapTest] 등록된 명령마다 이름 · 툴팁 · 분류가 있고, 기본 키가 같은 범위에서 겹치지 않으며, 패널 범위는 등록된 패널을 가리킨다(모드 범위는 층이 위라 `EditorToolModeTest` 가 본다)
 * @details 이름 · 툴팁이 빈 등록 줄은 컴파일되지 않는다(`SW_EDITOR_COMMAND`). 여기서는 줄끼리의 관계를 본다.
 */
SW_TEST_CASE( EditorShortcutMapTest, RegisteredCommandsAreDescribedAndDoNotShareKeys )
{
    EditorCommandSubsystem registry;
    EditorCommandSubsystem::appendRegistrations( registry );
    SW_REQUIRE_TRUE( registry.getCommands().empty() == false );
    string report;
    SW_EXPECT_TRUE_MSG( registry.validate( report ), report.c_str() );
    SW_EXPECT_EQUAL( uint32{ 0 }, EditorShortcutMap::makeDefaultMapDef( registry.getCommands() ).countAllSameLayerInputConflicts( "registered editor commands" ) );
    for ( const EditorCommandDesc& desc : registry.getCommands() )
    {
        const bool bDescribed = desc._label.empty() == false && desc._tooltip.empty() == false && string_view{ desc._pCategory }.empty() == false;
        SW_EXPECT_TRUE_MSG( bDescribed, desc._id.c_str() );
        const bool bKnownPanel = desc._keyScope._type != EditorKeyScopeType::Panel || NamedEntryRegistry<EditorPanelRegistration>::find( desc._keyScope._pName ) != nullptr;
        SW_EXPECT_TRUE_MSG( bKnownPanel, desc._id.c_str() );
    }
    SW_EXPECT_TRUE( registry.findMenu( EditorMenuType::ViewportAlign ) != nullptr ); // 씬 뷰 도구 모음이 이 메뉴를 제자리에서 그린다
}

/**
 * @brief [EditorShortcutMapTest] 코드 액션마다 단축키 창에 보일 이름 · 설명과 기본 키가 있고, 범위의 패널이 등록되어 있다
 */
SW_TEST_CASE( EditorShortcutMapTest, CodeActionsAreDescribed )
{
    for ( const EditorInputAction action : EnumRange<EditorInputAction>{} )
    {
        const EditorInputActionInfo&    info     = EnumNameCache::getEnumData<EditorInputActionInfo>( action );
        const EnumeratorEditorMetadata& metadata = EnumNameCache::findEnumValueEditorMetadata( EnumNameCache::findEnumInfo<EditorInputAction>(), static_cast<int64>( action ) );
        const bool                      bNamed   = string_view{ info._pName }.empty() == false && metadata._displayName.empty() == false;
        SW_EXPECT_TRUE_MSG( bNamed, EnumNameCache::getEnumName( action ) );
        SW_EXPECT_TRUE_MSG( metadata._tooltip.empty() == false, info._pName );
        SW_EXPECT_TRUE_MSG( info._arrKey[0].isBound(), info._pName );
        const bool bKnownPanel = info._keyScope._type != EditorKeyScopeType::Panel || NamedEntryRegistry<EditorPanelRegistration>::find( info._keyScope._pName ) != nullptr;
        SW_EXPECT_TRUE_MSG( bKnownPanel, info._pName );
    }
}

/**
 * @brief [EditorShortcutMapTest] 기본 키가 없는 명령은 빈 키 자리를 받아 단축키 창에서 키를 줄 수 있고, 대상이 있어야 하는 맥락 메뉴 명령은 자리가 없다
 */
SW_TEST_CASE( EditorShortcutMapTest, CommandWithoutDefaultKeyCanBeGivenOne )
{
    using Internal = EditorShortcutMapTestInternal;

    const vector<EditorCommandDesc> listCommand = { Internal::makeCommand( "test.noKeyA", EditorCommandInfo( "Test" ) ), Internal::makeCommand( "test.noKeyB", EditorCommandInfo( "Test" ) ),
                                                    Internal::makeCommand( "test.context", EditorCommandInfo( "Test" ).inContextMenu( EditorCommandTargetType::GameObject, 100 ) ),
                                                    Internal::makeCommand( "test.bound", EditorCommandInfo( "Test" ).withKey( Key::K, ModifierKey::Ctrl ) ) };

    EditorShortcutMap shortcuts;
    InputMap&         map = shortcuts.getInputMap();
    map.setDef( EditorShortcutMap::makeDefaultMapDef( listCommand ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, map.getDef().countAllSameLayerInputConflicts( "test" ) ); // 빈 자리끼리는 겹치지 않는다
    SW_EXPECT_TRUE( shortcuts.hasShortcut( "test.noKeyA" ) == false );
    SW_EXPECT_TRUE( map.getDef().getBindingCount( hashed_string( "test.context" ) ) == 0 );
    string label;
    shortcuts.formatShortcutLabel( "test.noKeyA", label );
    SW_EXPECT_TRUE( label.empty() );

    // 겹친 상대에게 줄 조합이 없으므로 바꾸기는 하지 않는다.
    hashed_string conflict;
    SW_EXPECT_TRUE( shortcuts.rebindShortcut( "test.noKeyA", Key::K, ModifierKey::Ctrl, conflict ) == false );
    SW_EXPECT_TRUE( conflict == hashed_string( "test.bound" ) );
    SW_EXPECT_TRUE( shortcuts.swapShortcut( "test.noKeyA", "test.bound", Key::K, ModifierKey::Ctrl ) == false );
    SW_EXPECT_TRUE( shortcuts.hasShortcut( "test.noKeyA" ) == false );

    const hashed_string action( "test.noKeyA" );
    SW_REQUIRE_TRUE( map.editDef()->rebindKeyShortcut( action, 0, Key::J, ModifierKey::Ctrl ) );
    SW_EXPECT_TRUE( shortcuts.isShortcutModified( "test.noKeyA" ) );
    shortcuts.formatShortcutLabel( "test.noKeyA", label );
    SW_EXPECT_TRUE( label == "Ctrl+J" );
    SW_REQUIRE_TRUE( map.editDef()->resetActionToDefault( action ) );
    SW_EXPECT_TRUE( shortcuts.hasShortcut( "test.noKeyA" ) == false );
    SW_EXPECT_TRUE( shortcuts.isShortcutModified( "test.noKeyA" ) == false );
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
    const hashed_string globalLayer{ EditorKeyScope::global().getLayerName().c_str() };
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
