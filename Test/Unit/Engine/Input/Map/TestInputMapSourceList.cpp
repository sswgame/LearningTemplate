// InputMapSourceList — 입력 맵 묶음: 차례대로 쌓기, 레이어 겹침, 차이(덮기 · 지우기), 재배치 우선순위, 파일별 저장 글, 저장소의 모든 게임 묶음(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/fixed_string.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Input/Map/CommonInputActions.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Input/Map/InputMapSourceList.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    struct InputMapSourceListTestUtil
    {
        /** @brief 시험 묶음 폴더의 파일 이름들로 읽는 차례를 만듭니다. */
        static vector<AssetID> makeList( std::initializer_list<const utf8*> listName )
        {
            vector<AssetID> listAsset;
            for ( const utf8* pName : listName )
            {
                fixed_string<constant::buffer::kMax64> fileName;
                formatstring( fileName.data(), fileName.capacity(), "%#.input.xml", pName );
                listAsset.push_back( AssetID{ AssetPaths::makeAssetID( "game/playground/input/bundletest", fileName ) } );
            }
            return listAsset;
        }

        /** @brief 액션 첫 바인딩의 슬롯입니다. */
        static InputSlot firstSlot( const InputMap& map, const utf8* pAction )
        {
            const ActionBinding* pBinding = map.getBinding( hashed_string( pAction ), 0 );
            SW_EXPECT_TRUE( pBinding != nullptr );
            return pBinding != nullptr ? pBinding->_arrSlot[0] : InputSlot{};
        }
    };
    using Util = InputMapSourceListTestUtil;
} // namespace

/**
 * @brief [InputMapSourceListTest] 게임 설정 파일의 줄 차례대로 쌓인다 — 덮기는 레이어를 물려받고, 지운 액션은 없다
 */
SW_TEST_CASE( InputMapSourceListTest, SettingsFileStacksMapsInOrder )
{
    InputMap map;
    SW_REQUIRE_TRUE( InputMapSourceList::loadFromSettings( map, AssetID{ "game/playground/input/bundletest/data/gamesettings.xml" } ) );

    SW_EXPECT_EQUAL( uint32{ 2 }, map.getSourceCount() );
    SW_EXPECT_TRUE( map.hasAction( hashed_string( "Move" ) ) );
    SW_EXPECT_FALSE( map.hasAction( hashed_string( "Menu" ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputSlot::fromKey( Key::F ) );
    SW_EXPECT_TRUE( map.findBindingLayer( hashed_string( "Use" ), 0 ) == hashed_string( "Common" ) );
    SW_EXPECT_TRUE( map.isActionOverride( hashed_string( "Use" ) ) );
    SW_EXPECT_TRUE( map.findActionSourceIndex( hashed_string( "Use" ) ) == uint32{ 1 } );
    SW_EXPECT_TRUE( map.findActionSourceIndex( hashed_string( "Move" ) ) == uint32{ 0 } );
}

/**
 * @brief [InputMapSourceListTest] 게임 설정 파일 판별은 팩 안의 그 자리만 본다 — 패널의 경로 칸이 맵 파일과 묶음을 가른다
 */
SW_TEST_CASE( InputMapSourceListTest, SettingsFileIsRecognizedByItsPlace )
{
    SW_EXPECT_TRUE( InputMapSourceList::isSettingsFile( "game/playground/data/gamesettings.xml" ) );
    SW_EXPECT_FALSE( InputMapSourceList::isSettingsFile( "game/playground/shooter3d/input/shooter.input.xml" ) );
    SW_EXPECT_FALSE( InputMapSourceList::isSettingsFile( "gamesettings.xml" ) );
}

/**
 * @brief [InputMapSourceListTest] 다른 레이어면 같은 키를 함께 쓴다. 함께 켜져 있으면 재배치 겹침으로는 본다
 */
SW_TEST_CASE( InputMapSourceListTest, DifferentLayersMayShareAKey )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "otherlayer" } ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == Util::firstSlot( map, "Game.Fire" ) );

    const hashed_string gameplay( "Gameplay" );
    const hashed_string common( "Common" );
    SW_EXPECT_TRUE( map.canLayersFireTogether( gameplay, common ) );
    string conflict;
    SW_EXPECT_TRUE( map.hasBindingConflict( InputSlot::fromKey( Key::W ), gameplay, conflict ) ); // Move 의 W 가 다른 레이어에 있다
    map.setLayerEnabled( common, false );
    SW_EXPECT_FALSE( map.canLayersFireTogether( gameplay, common ) );
    SW_EXPECT_FALSE( map.hasBindingConflict( InputSlot::fromKey( Key::W ), gameplay, conflict ) );
}

/**
 * @brief [InputMapSourceListTest] 같은 레이어의 같은 입력은 오류이고, 거절된 묶음은 맵을 비운다
 */
SW_TEST_CASE( InputMapSourceListTest, SameLayerSameInputIsRejected )
{
    SW_EXPECT_LOG( "InputMap.InputMapActionUsesSame" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    InputMap map;
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "samelayer" } ) ) );
    SW_EXPECT_TRUE( map.getActionNames().empty() );
    SW_EXPECT_EQUAL( uint32{ 0 }, map.getSourceCount() );
}

/**
 * @brief [InputMapSourceListTest] 겹침은 다 읽은 맵에서 본다 — 앞 파일끼리의 겹침을 뒤 차이가 풀면 맞는 묶음이다
 */
SW_TEST_CASE( InputMapSourceListTest, LaterDiffCanResolveAnEarlierClash )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "samelayer", "unsnarl" } ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputSlot::fromKey( Key::G ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Game.Clash" ) == InputSlot::fromKey( Key::E ) );
}

/**
 * @brief [InputMapSourceListTest] 한 액션을 두 파일이 덮으면 오류다 — 이기는 쪽이 읽는 차례에 달리지 않게
 */
SW_TEST_CASE( InputMapSourceListTest, OneDiffPerAction )
{
    SW_EXPECT_LOG( "InputMap.DiffTwice" );
    SW_EXPECT_LOG( "InputMap.InputMapInvalidAttributeValues" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    InputMap map;
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "unsnarl", "secondoverride" } ) ) );
}

/**
 * @brief [InputMapSourceListTest] 차이가 앞 파일에 없는 액션을 가리키면 오류다 — 공통 이름이 바뀌면 낡은 차이가 조용히 남지 않는다
 */
SW_TEST_CASE( InputMapSourceListTest, DiffOfUnknownActionIsRejected )
{
    SW_EXPECT_LOG( "InputMap.DiffUnknownAction" );
    SW_EXPECT_LOG( "InputMap.InputMapInvalidAttributeValues" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    InputMap map;
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "badtarget" } ) ) );
}

/**
 * @brief [InputMapSourceListTest] 문턱 값은 엔진 입력 설정의 것이라 맵 파일이 적으면 모르는 속성으로 읽기가 멈춘다
 */
SW_TEST_CASE( InputMapSourceListTest, ThresholdInAMapFileIsRejected )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    InputMap map;
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "mapwide" } ) ) );
}

/**
 * @brief [InputMapSourceListTest] 맵 전체 기본 레이어는 없다 — `defaultLayer` 는 모르는 속성이고, 레이어를 어디에도 적지 않은 바인딩은 오류다
 */
SW_TEST_CASE( InputMapSourceListTest, EveryBindingNamesItsLayer )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "InputMapXML.BindingLayerMissing" );
    SW_EXPECT_LOG( "InputMap.InputMapInvalidAttributeValues" );
    InputMap map;
    SW_EXPECT_FALSE( map.loadFromDetachedText( R"(<InputMap defaultLayer="Gameplay"/>)", "InputMapDefaultLayer" ) );
    SW_EXPECT_FALSE( map.loadFromDetachedText( R"(<InputMap>
  <action name="Game.Jump" trigger="Pressed"><bind source="Key" code="Space"/></action>
</InputMap>)",
                                               "InputMapNoLayer" ) );
    SW_EXPECT_FALSE( map.hasAction( hashed_string( "Game.Jump" ) ) );
}

/**
 * @brief [InputMapSourceListTest] 뒤 파일의 가상 커서는 앞뒤 파일의 패드 바인딩과 함께 검사한다
 */
SW_TEST_CASE( InputMapSourceListTest, VirtualCursorIsCheckedAgainstAllSources )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "cursor" } ) ) );
    SW_EXPECT_TRUE( map.getVirtualCursorStick() == InputMapVirtualCursor::LeftStick );

    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "cursorclash", "cursor" } ) ) );
}

/**
 * @brief [InputMapSourceListTest] 레이어에 적은 가상 커서는 그 레이어가 발화하는 동안만 켜지고, 함께 발화하지 않는 레이어의 패드 바인딩은 막지 않는다 — 같은 레이어의 패드 A 는 거절한다
 */
SW_TEST_CASE( InputMapSourceListTest, LayerVirtualCursorFollowsItsLayer )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadFromDetachedText( R"(<InputMap>
  <layers><layer name="Command" enabled="0" virtualCursor="LeftStick"/></layers>
  <action name="Game.Accept" layer="Gameplay" trigger="Pressed"><bind source="Gamepad" code="A"/></action>
  <action name="Command.Select" layer="Command" trigger="Pressed"><bind source="Mouse" code="Left"/></action>
</InputMap>)",
                                               "InputMapSourceListTest" ) );
    const hashed_string command( "Command" );
    SW_EXPECT_TRUE( map.getVirtualCursorStick() == InputMapVirtualCursor::Off );
    Subscription pushed = map.pushLayer( command );
    SW_EXPECT_TRUE( map.getVirtualCursorStick() == InputMapVirtualCursor::LeftStick );
    pushed.reset();
    SW_EXPECT_TRUE( map.getVirtualCursorStick() == InputMapVirtualCursor::Off );

    // 함께 켤 묶음은 쌓기 전에 본다 — 커서 레이어와 패드 A 를 묶은 레이어는 함께 켜지 못한다.
    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_TRUE( map.canStackLayers( { command }, "InputMapSourceListTest" ) );
    SW_EXPECT_TRUE( map.canStackLayers( { hashed_string( "Gameplay" ) }, "InputMapSourceListTest" ) );
    SW_EXPECT_FALSE( map.canStackLayers( { hashed_string( "Gameplay" ), command }, "InputMapSourceListTest" ) );

    SW_EXPECT_FALSE( map.loadFromDetachedText( R"(<InputMap>
  <layers><layer name="Command" enabled="0" virtualCursor="LeftStick"/></layers>
  <action name="Command.Select" layer="Command" trigger="Pressed"><bind source="Gamepad" code="A"/></action>
</InputMap>)",
                                               "InputMapSourceListTest" ) );
}

/**
 * @brief [InputMapSourceListTest] 다 읽은 뒤 검사에서 진 다시 읽기는 쓰던 맵(액션 · 가상 커서 · 파일 기록)을 그대로 둔다
 */
SW_TEST_CASE( InputMapSourceListTest, FailedReloadKeepsThePreviousMap )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadFromDetachedText( R"(<InputMap>
  <action name="Game.Jump" layer="Gameplay" trigger="Pressed"><bind source="Key" code="Space"/></action>
</InputMap>)",
                                               "InputMapOld" ) );

    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_FALSE( map.loadFromDetachedText( R"(<InputMap virtualCursor="LeftStick">
  <action name="Menu.Accept" layer="Menu" trigger="Pressed"><bind source="Gamepad" code="A"/></action>
</InputMap>)",
                                               "InputMapNew" ) );

    SW_EXPECT_TRUE( map.hasAction( hashed_string( "Game.Jump" ) ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, map.getBindingCount( hashed_string( "Game.Jump" ) ) );
    SW_EXPECT_FALSE( map.hasAction( hashed_string( "Menu.Accept" ) ) );
    SW_EXPECT_TRUE( map.getVirtualCursorStick() == InputMapVirtualCursor::Off );
    SW_REQUIRE_EQUAL( uint32{ 1 }, map.getSourceCount() );
    SW_EXPECT_EQUAL( string( "InputMapOld" ), map.getSourceAssetPath( 0 ) );
}

/**
 * @brief [InputMapSourceListTest] 우선순위는 공통 < 게임 차이 < 플레이어 재배치다 — 재배치가 이기고, 기본으로 되돌리면 차이의 키다
 */
SW_TEST_CASE( InputMapSourceListTest, PlayerRebindWinsOverDiffAndResetsToIt )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "diff" } ) ) );
    const hashed_string action( "Use" );
    SW_REQUIRE_TRUE( map.rebindSlot( action, InputSlot::fromKey( Key::H ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputSlot::fromKey( Key::H ) );

    InputSlot defaultSlot;
    SW_REQUIRE_TRUE( map.findDefaultRebindSlot( action, 0, defaultSlot ) );
    SW_EXPECT_TRUE( defaultSlot == InputSlot::fromKey( Key::F ) );
    map.resetAllBindingsToDefault();
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputSlot::fromKey( Key::F ) );
}

/**
 * @brief [InputMapSourceListTest] 저장 글은 파일마다 자기 몫이다 — 공통 파일은 덮이고 지워진 정의를 잃지 않고, 차이 파일은 차이만 쓰며, 다시 읽으면 같은 글이다
 */
SW_TEST_CASE( InputMapSourceListTest, SourceTextRoundTripsPerFile )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "diff" } ) ) );

    string commonText;
    string diffText;
    SW_REQUIRE_TRUE( map.writeSourceText( 0, commonText ) && map.writeSourceText( 1, diffText ) );
    SW_EXPECT_TRUE( commonText.find( "name=\"Menu\"" ) != string::npos ); // 뒤 파일이 지웠어도 정의는 이 파일의 것이다
    SW_EXPECT_TRUE( commonText.find( "code=\"E\"" ) != string::npos );    // 뒤 파일이 덮기 전의 키
    SW_EXPECT_TRUE( diffText.find( "<override" ) != string::npos );
    SW_EXPECT_TRUE( diffText.find( "<remove" ) != string::npos );
    SW_EXPECT_TRUE( diffText.find( "name=\"Move\"" ) == string::npos );

    InputMap reread;
    SW_REQUIRE_TRUE( reread.loadSources( Util::makeList( { "common", "diff" } ) ) );
    string rereadDiff;
    SW_REQUIRE_TRUE( reread.writeSourceText( 1, rereadDiff ) );
    SW_EXPECT_EQUAL( diffText, rereadDiff );
}

/**
 * @brief [InputMapSourceListTest] 패널이 덮은 액션을 지우면 차이 파일에 지우기로 남는다 — 앞 파일의 정의가 다시 살아나지 않게
 */
SW_TEST_CASE( InputMapSourceListTest, RemovingAnOverrideBecomesARemove )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "diff" } ) ) );
    SW_REQUIRE_TRUE( map.removeAction( hashed_string( "Use" ) ) );
    string diffText;
    SW_REQUIRE_TRUE( map.writeSourceText( 1, diffText ) );
    SW_EXPECT_TRUE( diffText.find( "<override" ) == string::npos );
    SW_EXPECT_TRUE( diffText.find( "<remove name=\"Use\"" ) != string::npos );
}

/**
 * @brief [InputMapSourceListTest] 키트 맵은 등록 차례가 아니라 id 순이고, 같은 id 는 거절한다
 */
SW_TEST_CASE( InputMapSourceListTest, ExtensionsAreOrderedByID )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    InputMapExtensionRegistrySubsystem registry;
    const InputMapExtension            second{ "b.input", "common/input/kits/b.input.xml" };
    const InputMapExtension            first{ "a.input", "common/input/kits/a.input.xml" };
    const InputMapExtension            duplicate{ "a.input", "common/input/kits/other.input.xml" };
    SW_EXPECT_TRUE( registry.registerEntry( &second ) );
    SW_EXPECT_TRUE( registry.registerEntry( &first ) );
    SW_EXPECT_FALSE( registry.registerEntry( &duplicate ) );

    vector<AssetID> listAsset;
    registry.appendAssets( listAsset );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAsset.size() );
    SW_EXPECT_EQUAL( string( first._pAssetPath ), listAsset[0].str() );
    SW_EXPECT_EQUAL( string( second._pAssetPath ), listAsset[1].str() );

    registry.unregisterEntry( &first );
    listAsset.clear();
    registry.appendAssets( listAsset );
    SW_EXPECT_EQUAL( size_t{ 1 }, listAsset.size() );
}

/**
 * @brief [InputMapSourceListTest] 공용 이름 표가 공통 파일과 맞고, 공통 파일을 모두 쌓아도 겹치지 않는다
 */
SW_TEST_CASE( InputMapSourceListTest, CommonActionTableMatchesTheCommonFiles )
{
    vector<AssetID> listAsset;
    for ( const utf8* pName : { "move", "traversal", "look", "camera", "camerapan", "cameraorbit", "menu", "time", "fastforward", "interact" } )
    {
        fixed_string<constant::buffer::kMax64> fileName;
        formatstring( fileName.data(), fileName.capacity(), "%#.input.xml", pName );
        listAsset.push_back( AssetID{ AssetPaths::makeAssetID( "common/input", fileName ) } );
    }
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( listAsset ) );
    for ( const utf8* pAction :
          { CommonInputActions::kMove, CommonInputActions::kJump, CommonInputActions::kSprint, CommonInputActions::kLook, CommonInputActions::kToggleMouseLock, CommonInputActions::kCameraPan, CommonInputActions::kCameraRotate,
            CommonInputActions::kCameraLook, CommonInputActions::kCameraLookHold, CommonInputActions::kCameraZoom, CommonInputActions::kInteract, CommonInputActions::kStatus, CommonInputActions::kPause, CommonInputActions::kSlower,
            CommonInputActions::kFaster, CommonInputActions::kFastForward } )
    {
        SW_EXPECT_TRUE_MSG( map.hasAction( hashed_string( pAction ) ), pAction );
    }
}

/**
 * @brief [InputMapSourceListTest] 모든 게임 프리셋의 묶음이 읽히고 겹침이 없다 — 활성 게임만 보는 쿠킹 · 시나리오가 놓치는 다른 게임까지 커밋 전에 잡는다
 */
SW_TEST_CASE( InputMapSourceListTest, EveryGamePackSourceListLoads )
{
    const AbsolutePath   presetFolder = ProcessRoots::get()._project.join( "Config/Game" );
    vector<AbsolutePath> listPreset;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( presetFolder, ".json", listPreset, ScanDepth::TopOnly ) );
    SW_REQUIRE_TRUE( listPreset.empty() == false );
    for ( const AbsolutePath& presetPath : listPreset )
    {
        GameConfig preset;
        SW_REQUIRE_TRUE_MSG( ConfigSubsystem::readConfigFile( preset, presetPath ) == ReadResult::Read, presetPath.c_str() );
        SW_EXPECT_TRUE_MSG( InputMapSourceList::validatePack( preset._packRoot.get() ), presetPath.c_str() );
    }
}
