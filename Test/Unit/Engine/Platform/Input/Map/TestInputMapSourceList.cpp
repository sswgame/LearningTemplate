// InputMapSourceList — 입력 맵 묶음: 차례대로 쌓기, 레이어 겹침, 차이(덮기 · 지우기), 재배치 우선순위, 파일별 저장 글, 저장소의 모든 게임 묶음(nogpu).
#include "pch.h"

#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/GameConfig.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"

SW_TEST_FILE_BEGIN( TestInputMapSourceList )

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
                formatstring( fileName, "%#.input.xml", pName );
                listAsset.push_back( AssetID{ AssetPaths::makeAssetID( "dev/engine/input/bundle_test", fileName ) } );
            }
            return listAsset;
        }

        /** @brief 액션 첫 바인딩의 슬롯입니다. */
        static InputKey firstSlot( const InputMap& map, const utf8* pAction )
        {
            const ActionBinding* pBinding = map.getDef().getBinding( hashed_string( pAction ), 0 );
            SW_EXPECT_TRUE( pBinding != nullptr );
            return pBinding != nullptr ? pBinding->_arrSlot[0] : InputKey{};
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
    SW_REQUIRE_TRUE( InputMapSourceList::loadFromSettings( map, AssetID{ "dev/engine/definitions/catalogs/bundle_test.gamesettings.xml" } ) );

    SW_EXPECT_EQUAL( uint32{ 2 }, map.getDef().getSourceCount() );
    SW_EXPECT_TRUE( map.getDef().hasAction( hashed_string( "Move" ) ) );
    SW_EXPECT_FALSE( map.getDef().hasAction( hashed_string( "Menu" ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputKey::fromKey( Key::F ) );
    SW_EXPECT_TRUE( map.getDef().findBindingLayer( hashed_string( "Use" ), 0 ) == hashed_string( "Common" ) );
    SW_EXPECT_TRUE( map.getDef().isActionOverride( hashed_string( "Use" ) ) );
    SW_EXPECT_TRUE( map.getDef().findActionSourceIndex( hashed_string( "Use" ) ) == uint32{ 1 } );
    SW_EXPECT_TRUE( map.getDef().findActionSourceIndex( hashed_string( "Move" ) ) == uint32{ 0 } );
}

/**
 * @brief [InputMapSourceListTest] 게임 설정 파일 판별은 팩 안의 그 자리만 본다 — 패널의 경로 칸이 맵 파일과 묶음을 가른다
 */
SW_TEST_CASE( InputMapSourceListTest, SettingsFileIsRecognizedByItsPlace )
{
    SW_EXPECT_TRUE( InputMapSourceList::isSettingsFile( "game/definitions/hub/hub.gamesettings.xml" ) );
    SW_EXPECT_FALSE( InputMapSourceList::isSettingsFile( "game/input/shooter_3d/shooter.input.xml" ) );
    SW_EXPECT_FALSE( InputMapSourceList::isSettingsFile( "gamesettings.xml" ) );
}

/**
 * @brief [InputMapSourceListTest] 다른 레이어면 같은 키를 함께 쓴다. 함께 켜져 있으면 재배치 겹침으로는 본다
 */
SW_TEST_CASE( InputMapSourceListTest, DifferentLayersMayShareAKey )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "other_layer" } ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == Util::firstSlot( map, "Game.Fire" ) );

    const hashed_string gameplay( "Gameplay" );
    const hashed_string common( "Common" );
    SW_EXPECT_TRUE( map.getLayerStack().canLayersFireTogether( gameplay, common, map.getDef() ) );
    string conflict;
    SW_EXPECT_TRUE( map.hasBindingConflict( InputKey::fromKey( Key::W ), gameplay, conflict ) ); // Move 의 W 가 다른 레이어에 있다
    map.editDef()->setLayerEnabled( common, false );
    SW_EXPECT_FALSE( map.getLayerStack().canLayersFireTogether( gameplay, common, map.getDef() ) );
    SW_EXPECT_FALSE( map.hasBindingConflict( InputKey::fromKey( Key::W ), gameplay, conflict ) );
}

/**
 * @brief [InputMapSourceListTest] 같은 레이어의 같은 입력은 오류이고, 거절된 묶음은 맵을 비운다
 */
SW_TEST_CASE( InputMapSourceListTest, SameLayerSameInputIsRejected )
{
    SW_EXPECT_LOG( "InputMap.InputMapActionUsesSame" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    InputMap map;
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "same_layer" } ) ) );
    SW_EXPECT_TRUE( map.getDef().getActionNames().empty() );
    SW_EXPECT_EQUAL( uint32{ 0 }, map.getDef().getSourceCount() );
}

/**
 * @brief [InputMapSourceListTest] 겹침은 다 읽은 맵에서 본다 — 앞 파일끼리의 겹침을 뒤 차이가 풀면 맞는 묶음이다
 */
SW_TEST_CASE( InputMapSourceListTest, LaterDiffCanResolveAnEarlierClash )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "same_layer", "unsnarl" } ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputKey::fromKey( Key::G ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Game.Clash" ) == InputKey::fromKey( Key::E ) );
}

/**
 * @brief [InputMapSourceListTest] 같은 묶음을 다시 읽으라 하면 파일이 그대로인 동안 읽어 둔 정의를 베끼고(앞 게임의 재배치는 남지 않는다), 파일이 바뀌면 다시 읽는다
 * @details 게임 인스턴스가 다시 설 때마다(시나리오 단계마다) 같은 묶음을 읽고 겹침을 검사하던 자리다. 베낀 맵은 새로 읽은 맵과 같아야 한다 —
 *          앞 인스턴스가 바꾼 바인딩이 다음 인스턴스로 새면 시나리오 결과가 앞 단계에 매인다.
 */
SW_TEST_CASE( InputMapSourceListTest, UnchangedSourceListIsCopiedAndChangedSourceListIsReadAgain )
{
    static constexpr const utf8* kMapWithE = R"(<InputMap><layers><layer name="Common" enabled="1" blockLower="0"/></layers>
<action name="Use" layer="Common" trigger="Pressed"><bind source="Keyboard" code="E"/></action></InputMap>)";
    static constexpr const utf8* kMapWithF = R"(<InputMap><layers><layer name="Common" enabled="1" blockLower="0"/></layers>
<action name="Use" layer="Common" trigger="Pressed"><bind source="Keyboard" code="F"/></action></InputMap>)";

    const test::ScopedScratchDomain domain;
    const AbsolutePath              filePath = domain.makeDiskPath( "reload.input.xml" );
    const vector<AssetID>           listAsset{ test::ScopedScratchDomain::makeID( "reload.input.xml" ) };
    const hashed_string             use( "Use" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, kMapWithE ).has_value() );
    const CacheStatsCounters* const pStats = CacheStatsHandleTestAccess::getCounters( CacheStats::getOrCreate( InputMap::kSourceListCacheName ) );
    SW_REQUIRE_TRUE( pStats != nullptr );
    const uint64 hitCount  = pStats->getHitCount();
    const uint64 missCount = pStats->getMissCount();

    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( listAsset ) );
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );
    SW_EXPECT_EQUAL( hitCount, pStats->getHitCount() );

    // 앞 게임이 남기는 것 — 재배치한 키와, 내려가며 비운 맵(`GameInstance::shutdown`).
    SW_REQUIRE_TRUE( map.rebindSlot( use, InputKey::fromKey( Key::G ) ) );
    SW_EXPECT_TRUE( map.getDef().isActionRemapped( use ) );
    map.clear();
    SW_EXPECT_FALSE( map.getDef().hasAction( use ) );

    SW_REQUIRE_TRUE( map.loadSources( listAsset ) );
    SW_EXPECT_EQUAL( hitCount + 1, pStats->getHitCount() ); // 읽어 둔 것을 썼다
    SW_EXPECT_EQUAL( missCount + 1, pStats->getMissCount() );
    SW_EXPECT_EQUAL( uint32{ 1 }, map.getDef().getSourceCount() );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputKey::fromKey( Key::E ) );
    SW_EXPECT_FALSE( map.getDef().isActionRemapped( use ) );
    SW_EXPECT_TRUE( map.getDef().findBindingLayer( use, 0 ) == hashed_string( "Common" ) );

    // 파일이 바뀌면 다시 읽는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( filePath, kMapWithF ).has_value() );
    SW_REQUIRE_TRUE( map.loadSources( listAsset ) );
    SW_EXPECT_EQUAL( missCount + 2, pStats->getMissCount() );
    SW_EXPECT_EQUAL( hitCount + 1, pStats->getHitCount() );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputKey::fromKey( Key::F ) );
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
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "unsnarl", "second_override" } ) ) );
}

/**
 * @brief [InputMapSourceListTest] 묶음의 첫 파일도 같은 레이어 · 액션을 두 번 정의하지 못한다
 * @details 변이: 겹침을 더하는 파일에서만 보면 첫 파일의 뒤 `<layer>` 가 앞의 설정을 말없이 덮는다.
 */
SW_TEST_CASE( InputMapSourceListTest, FirstMapRejectsRepeatedLayersAndActions )
{
    SW_EXPECT_LOG( "InputMap.InputMapRedefinesLayerMap" );
    SW_EXPECT_LOG( "InputMap.InputMapDefinesActionMap" );
    SW_EXPECT_LOG( "InputMap.InputMapInvalidAttributeValues" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    const test::ScopedScratchDomain domain;
    const auto                      isRefused = [&domain]( const utf8* pFileName, const utf8* pText )
    {
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( pFileName ), pText ).has_value() );
        InputMap map;
        return map.loadSources( vector<AssetID>{ test::ScopedScratchDomain::makeID( pFileName ) } ) == false;
    };
    SW_EXPECT_TRUE( isRefused( "layers.input.xml", R"(<InputMap><layers><layer name="Common" enabled="1"/><layer name="Common" enabled="0"/></layers></InputMap>)" ) );
    SW_EXPECT_TRUE( isRefused( "actions.input.xml", R"(<InputMap><layers><layer name="Common" enabled="1"/></layers>
<action name="Use" layer="Common" trigger="Pressed"><bind source="Keyboard" code="E"/></action>
<action name="Use" layer="Common" trigger="Pressed"><bind source="Keyboard" code="F"/></action></InputMap>)" ) );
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
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "bad_target" } ) ) );
}

/**
 * @brief [InputMapSourceListTest] 문턱 값은 엔진 입력 설정의 것이라 맵 파일이 적으면 모르는 속성으로 읽기가 멈춘다
 */
SW_TEST_CASE( InputMapSourceListTest, ThresholdInAMapFileIsRejected )
{
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    InputMap map;
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "common", "map_wide" } ) ) );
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
  <action name="Game.Jump" trigger="Pressed"><bind source="Keyboard" code="Space"/></action>
</InputMap>)",
                                               "InputMapNoLayer" ) );
    SW_EXPECT_FALSE( map.getDef().hasAction( hashed_string( "Game.Jump" ) ) );
}

/**
 * @brief [InputMapSourceListTest] 뒤 파일의 가상 커서는 앞뒤 파일의 패드 바인딩과 함께 검사한다
 */
SW_TEST_CASE( InputMapSourceListTest, VirtualCursorIsCheckedAgainstAllSources )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "cursor" } ) ) );
    SW_EXPECT_TRUE( map.getDef().findActiveVirtualCursor( map.getLayerStack() ) == GamepadStick::Left );

    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_LOG( "InputMap.BundleRejected" );
    SW_EXPECT_FALSE( map.loadSources( Util::makeList( { "cursor_clash", "cursor" } ) ) );
}

/**
 * @brief [InputMapSourceListTest] 레이어에 적은 가상 커서는 그 레이어가 발화하는 동안만 켜지고, 함께 발화하지 않는 레이어의 패드 바인딩은 막지 않는다 — 같은 레이어의 패드 A 는 거절한다
 */
SW_TEST_CASE( InputMapSourceListTest, LayerVirtualCursorFollowsItsLayer )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadFromDetachedText( R"(<InputMap>
  <layers><layer name="Command" enabled="0" virtualCursor="Left"/></layers>
  <action name="Game.Accept" layer="Gameplay" trigger="Pressed"><bind source="Gamepad" code="A"/></action>
  <action name="Command.Select" layer="Command" trigger="Pressed"><bind source="Mouse" code="Left"/></action>
</InputMap>)",
                                               "InputMapSourceListTest" ) );
    const hashed_string command( "Command" );
    SW_EXPECT_TRUE( map.getDef().findActiveVirtualCursor( map.getLayerStack() ) == nullopt );
    Subscription pushed = map.pushLayer( command );
    SW_EXPECT_TRUE( map.getDef().findActiveVirtualCursor( map.getLayerStack() ) == GamepadStick::Left );
    pushed.reset();
    SW_EXPECT_TRUE( map.getDef().findActiveVirtualCursor( map.getLayerStack() ) == nullopt );

    // 함께 켤 묶음은 쌓기 전에 본다 — 커서 레이어와 패드 A 를 묶은 레이어는 함께 켜지 못한다.
    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_TRUE( map.getDef().canStackLayers( { command }, "InputMapSourceListTest" ) );
    SW_EXPECT_TRUE( map.getDef().canStackLayers( { hashed_string( "Gameplay" ) }, "InputMapSourceListTest" ) );
    SW_EXPECT_FALSE( map.getDef().canStackLayers( { hashed_string( "Gameplay" ), command }, "InputMapSourceListTest" ) );

    SW_EXPECT_FALSE( map.loadFromDetachedText( R"(<InputMap>
  <layers><layer name="Command" enabled="0" virtualCursor="Left"/></layers>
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
  <action name="Game.Jump" layer="Gameplay" trigger="Pressed"><bind source="Keyboard" code="Space"/></action>
</InputMap>)",
                                               "InputMapOld" ) );

    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_FALSE( map.loadFromDetachedText( R"(<InputMap virtualCursor="Left">
  <action name="Menu.Accept" layer="Menu" trigger="Pressed"><bind source="Gamepad" code="A"/></action>
</InputMap>)",
                                               "InputMapNew" ) );

    SW_EXPECT_TRUE( map.getDef().hasAction( hashed_string( "Game.Jump" ) ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, map.getDef().getBindingCount( hashed_string( "Game.Jump" ) ) );
    SW_EXPECT_FALSE( map.getDef().hasAction( hashed_string( "Menu.Accept" ) ) );
    SW_EXPECT_TRUE( map.getDef().findActiveVirtualCursor( map.getLayerStack() ) == nullopt );
    SW_REQUIRE_EQUAL( uint32{ 1 }, map.getDef().getSourceCount() );
    SW_EXPECT_EQUAL( string( "InputMapOld" ), map.getDef().getSourceAssetPath( 0 ) );
}

/**
 * @brief [InputMapSourceListTest] 다시 읽기 · 더하기가 실패하면 앞서 건 콜백이 그대로 불리고, 실패한 파일의 레이어 · 액션은 하나도 남지 않는다. 더하기가 되면 콜백은 이어진다
 * @details 회귀: 더하기는 맵에 바로 쓰고 나서 겹침을 봐, 거절된 파일의 액션이 맵에 남았다.
 */
SW_TEST_CASE( InputMapSourceListTest, FailedReadsKeepTheCallbacks )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "clash.input.xml" ), R"(<InputMap><layers><layer name="Extra"/></layers>
<action name="Extra.Wave" layer="Extra"><bind source="Keyboard" code="V"/></action>
<action name="Extra.Clash" layer="Gameplay"><bind source="Keyboard" code="Space"/></action></InputMap>)" )
                         .has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "more.input.xml" ), R"(<InputMap><action name="Extra.Wave" layer="Gameplay"><bind source="Keyboard" code="V"/></action></InputMap>)" ).has_value() );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, test::InputTestUtil::makeSettings() ) );
    InputMap& map = input.getInputMap();
    SW_REQUIRE_TRUE( map.loadFromDetachedText( R"(<InputMap><action name="Game.Jump" layer="Gameplay" trigger="Pressed"><bind source="Keyboard" code="Space"/></action></InputMap>)", "InputMapOld" ) );
    uint32             jumpCount = 0;
    const Subscription jump      = map.bindActionCallback( hashed_string( "Game.Jump" ), [&jumpCount]() { ++jumpCount; } );

    SW_EXPECT_LOG( "InputMap.InputMapActionBindsVirtual" );
    SW_EXPECT_LOG( "InputMap.InputMapActionUsesSame" );
    SW_EXPECT_FALSE( map.loadFromDetachedText( R"(<InputMap virtualCursor="Left"><action name="Menu.Accept" layer="Menu"><bind source="Gamepad" code="A"/></action></InputMap>)", "InputMapNew" ) );
    InputMap clash;
    SW_REQUIRE_TRUE( clash.loadFromAsset( test::ScopedScratchDomain::makeID( "clash.input.xml" ) ) );
    SW_EXPECT_FALSE( map.appendMap( clash ) );
    SW_EXPECT_FALSE( map.getDef().hasAction( hashed_string( "Extra.Wave" ) ) || map.getDef().hasAction( hashed_string( "Extra.Clash" ) ) );
    SW_EXPECT_FALSE( map.getDef().hasLayer( hashed_string( "Extra" ) ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, map.getDef().getSourceCount() );
    InputMap more;
    SW_REQUIRE_TRUE( more.loadFromAsset( test::ScopedScratchDomain::makeID( "more.input.xml" ) ) );
    SW_EXPECT_TRUE( map.appendMap( more ) );
    SW_EXPECT_TRUE( map.getDef().hasAction( hashed_string( "Extra.Wave" ) ) );

    SW_EXPECT_TRUE( input.postRawEvent( RawInputEvent::makeKeyDown( Key::Space ) ) );
    input.beginFrame( RealSeconds{ 0.016f } );
    input.endFrame();
    SW_EXPECT_EQUAL( uint32{ 1 }, jumpCount );
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [InputMapSourceListTest] 우선순위는 공통 < 게임 차이 < 플레이어 재배치다 — 재배치가 이기고, 기본으로 되돌리면 차이의 키다
 */
SW_TEST_CASE( InputMapSourceListTest, PlayerRebindWinsOverDiffAndResetsToIt )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "diff" } ) ) );
    const hashed_string action( "Use" );
    SW_REQUIRE_TRUE( map.rebindSlot( action, InputKey::fromKey( Key::H ) ) );
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputKey::fromKey( Key::H ) );

    SW_EXPECT_TRUE( map.getDef().getDefaultBinding( action, 0 )->_arrSlot[0] == InputKey::fromKey( Key::F ) );
    map.editDef()->resetAllBindingsToDefault();
    SW_EXPECT_TRUE( Util::firstSlot( map, "Use" ) == InputKey::fromKey( Key::F ) );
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
    SW_REQUIRE_TRUE( map.getDef().writeSourceText( 0, commonText ) && map.getDef().writeSourceText( 1, diffText ) );
    SW_EXPECT_TRUE( commonText.find( "name=\"Menu\"" ) != string::npos ); // 뒤 파일이 지웠어도 정의는 이 파일의 것이다
    SW_EXPECT_TRUE( commonText.find( "code=\"E\"" ) != string::npos );    // 뒤 파일이 덮기 전의 키
    SW_EXPECT_TRUE( diffText.find( "<override" ) != string::npos );
    SW_EXPECT_TRUE( diffText.find( "<remove" ) != string::npos );
    SW_EXPECT_TRUE( diffText.find( "name=\"Move\"" ) == string::npos );

    InputMap reread;
    SW_REQUIRE_TRUE( reread.loadSources( Util::makeList( { "common", "diff" } ) ) );
    string rereadDiff;
    SW_REQUIRE_TRUE( reread.getDef().writeSourceText( 1, rereadDiff ) );
    SW_EXPECT_EQUAL( diffText, rereadDiff );
}

/**
 * @brief [InputMapSourceListTest] 패널이 덮은 액션을 지우면 차이 파일에 지우기로 남는다 — 앞 파일의 정의가 다시 살아나지 않게
 */
SW_TEST_CASE( InputMapSourceListTest, RemovingAnOverrideBecomesARemove )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( Util::makeList( { "common", "diff" } ) ) );
    SW_REQUIRE_TRUE( map.editDef()->removeAction( hashed_string( "Use" ) ) );
    string diffText;
    SW_REQUIRE_TRUE( map.getDef().writeSourceText( 1, diffText ) );
    SW_EXPECT_TRUE( diffText.find( "<override" ) == string::npos );
    SW_EXPECT_TRUE( diffText.find( "<remove name=\"Use\"" ) != string::npos );
}

/**
 * @brief [InputMapSourceListTest] 공통 맵은 차이 없이도 겹치지 않고, 그 맵에서 만든 이름 상수(`CommonInputActions`)가 읽은 맵의 액션 · 레이어다. 가상 커서는 켜지 않는다(미니게임 레이어의 몫)
 */
SW_TEST_CASE( InputMapSourceListTest, CommonMapLoadsAloneAndHasItsGeneratedNames )
{
    InputMap map;
    SW_REQUIRE_TRUE( map.loadSources( { AssetID{ "common/input/common.input.xml" } } ) );
    SW_EXPECT_TRUE( map.getDef().findActiveVirtualCursor( map.getLayerStack() ) == nullopt );
    // 상수는 configure 때의 맵 글이다 — 생성 단계가 낡으면(맵을 고치고 다시 구성하지 않은 빌드) 여기서 어긋난다.
    SW_EXPECT_TRUE( map.getDef().hasAction( CommonInputActions::kMove ) );
    SW_EXPECT_TRUE( map.getDef().hasAction( CommonInputActions::kCameraLookHold ) );
    SW_EXPECT_TRUE( map.getDef().hasLayer( CommonInputActions::Layer::kMovement ) );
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
        SW_REQUIRE_TRUE_MSG( ConfigReader::readConfigFile( preset, presetPath ) == ReadResult::Read, presetPath.c_str() );
        SW_EXPECT_TRUE_MSG( InputMapSourceList::validatePack( preset._packRoot.get() ), presetPath.c_str() );
    }
}

SW_TEST_FILE_END()
