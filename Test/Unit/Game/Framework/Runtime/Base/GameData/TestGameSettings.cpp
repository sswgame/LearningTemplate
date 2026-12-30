#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Platform/Input/Map/InputMapSourceList.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Diagnostics/CacheStatsHandleTestAccess.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"

SW_TEST_FILE_BEGIN( TestGameSettings )

// GameSettingsTest — 공용 팩에서 읽는 필수 데이터(<RequiredData type pack>)와 그 자리 규칙, 엔진이 읽는 `<Engine>` 요소는 건너뛰기(nogpu).

/**
 * @brief [GameSettingsTest] <RequiredData> 는 종류마다 팩을 적고, 자리는 그 팩 안의 등록 줄 규칙이다(공용 팩의 아이템 · 외형)
 */
SW_TEST_CASE( GameSettingsTest, RequiredDataNamesThePackOfAType )
{
    sw::GameSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( R"(<GameSettings startMap="game/maps/test/start.scene.xml" defaultLanguage="ko_kr">
  <RequiredData type="items" pack="common"/>
  <RequiredData type="appearance" pack="common"/>
</GameSettings>)",
                                                    "GameSettingsTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), settings._mapRequiredDataPack.size() );
    SW_EXPECT_EQUAL( sw::string( "common" ), settings._mapRequiredDataPack.at( "items" ) );

    sw::string path;
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeTypePath( "common", "items", path ) );
    SW_EXPECT_EQUAL( sw::string( "common/definitions/catalogs/common.items.xml" ), path );
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeTypePath( "common", "appearance", path ) );
    SW_EXPECT_EQUAL( sw::string( "common/definitions/appearance" ), path );
}

/**
 * @brief [GameSettingsTest] 게임 팩의 <Depends> 로 닿은 공용 팩의 종류는 게임 팩 기준으로 풀리지 않는다 — 쿠커가 공용 팩에서는 <RequiredData> 줄만 굽기 때문이다
 */
SW_TEST_CASE( GameSettingsTest, SharedPackTypeThroughDependsIsRefused )
{
    sw::string                 path;
    const sw::expected<void> found = sw::GamePackDataUtil::tryMakeTypePath( "game", "items", path ); // 게임 팩은 <Depends pack="common"/>, items 는 common 매니페스트의 줄
    SW_REQUIRE_FALSE( found.has_value() );
    SW_EXPECT_TRUE( found.error().message().find( "<RequiredData type pack>" ) != sw::string_view::npos );
    SW_EXPECT_EQUAL( sw::string_view( "items, common" ), found.error().detail() );
    SW_EXPECT_TRUE( path.empty() );
}

/**
 * @brief [GameSettingsTest] 같은 파일의 `<Engine>` 요소는 `PackEngineSettings` 의 것이라 `GameSettings` 는 건너뛰고 자기 칸만 읽는다
 */
SW_TEST_CASE( GameSettingsTest, SkipsTheEngineElement )
{
    const sw::string xml = "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\">"
                           "<Engine _windowTitle=\"Probe Game\" _uiScaleSettings=\"engine/settings/ui_scale.xml\" _uiThemes=\"engine/settings/ui_themes.xml\" _uiOptionsMenu=\"engine/ui/screens/options.ui.xml\" />"
                           "</GameSettings>";
    sw::GameSettings gameSettings;
    SW_REQUIRE_TRUE( gameSettings.loadFromDetachedText( xml, "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "game/probe/maps/start.scene.xml" ), gameSettings._startMap.get() );

    sw::PackEngineSettings engineSettings;
    SW_REQUIRE_TRUE( engineSettings.loadFromDetachedText( xml, "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "Probe Game" ), engineSettings._windowTitle );
}

/**
 * @brief [GameSettingsTest] 입력 맵 묶음(`<inputMap path>`)은 설정을 읽을 때 적은 차례대로 함께 읽힌다 — 게임 인스턴스가 같은 파일을 묶음용으로 다시 열지 않는다
 * @details 음성 대조: 건너뛰는 원소로만 두면 목록이 비어, 묶음을 적은 게임이 입력 맵 없이 선다.
 */
SW_TEST_CASE( GameSettingsTest, InputMapLinesAreReadWithTheSettings )
{
    sw::GameSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\">"
                                                    "<inputMap path=\"game/probe/input/common.input.xml\"/><inputMap path=\"game/probe/input/probe.input.xml\"/>"
                                                    "</GameSettings>",
                                                    "probe" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), settings._listInputMap.size() );
    SW_EXPECT_EQUAL( sw::string( "game/probe/input/common.input.xml" ), settings._listInputMap[0].str() );
    SW_EXPECT_EQUAL( sw::string( "game/probe/input/probe.input.xml" ), settings._listInputMap[1].str() );

    // 다시 읽으면 앞 묶음이 남지 않는다(새 값에 읽어 옮긴다).
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\" />", "probe" ) );
    SW_EXPECT_TRUE( settings._listInputMap.empty() );
}

/**
 * @brief [GameSettingsTest] 온라인 식별자(지역 · 상품 카탈로그 · 재화 둘 · 순위표 · 상위 줄 수)는 데이터다 — 적지 않으면 비어 있고(코드 기본값이 없다) 쓰는 쪽이 오류로 거절한다
 */
SW_TEST_CASE( GameSettingsTest, OnlineIdentifiersComeFromData )
{
    sw::GameSettings written;
    // 시작 맵 · 기본 언어는 필수 칸이라 두 글 모두 적는다 — 이 테스트는 온라인 칸만 본다.
    SW_REQUIRE_TRUE( written.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\" onlineRegion=\"kr\""
                                                   " onlineOfferCatalog=\"game/probe/data/probe.offers.xml\" onlineSoftCurrency=\"cur.coin\" onlineHardCurrency=\"cur.star\""
                                                   " onlineLeaderboard=\"probe_board\" onlineLeaderboardTopCount=\"7\" />",
                                                   "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "kr" ), written._onlineRegion );
    SW_EXPECT_EQUAL( sw::string( "game/probe/data/probe.offers.xml" ), written._onlineOfferCatalog.get() );
    SW_EXPECT_EQUAL( sw::string( "cur.coin" ), written._onlineSoftCurrency );
    SW_EXPECT_EQUAL( sw::string( "cur.star" ), written._onlineHardCurrency );
    SW_EXPECT_EQUAL( sw::string( "probe_board" ), written._onlineLeaderboard );
    SW_EXPECT_EQUAL( 7, written._onlineLeaderboardTopCount );

    sw::GameSettings bare;
    SW_REQUIRE_TRUE( bare.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\" />",
                                                "probe" ) );
    SW_EXPECT_TRUE( bare._onlineRegion.empty() && bare._onlineSoftCurrency.empty() && bare._onlineHardCurrency.empty() && bare._onlineLeaderboard.empty() );
    SW_EXPECT_FALSE( bare._onlineOfferCatalog.isSet() );
    SW_EXPECT_EQUAL( 0, bare._onlineLeaderboardTopCount );
}

/**
 * @brief [GameSettingsTest] 같은 칸 · 같은 종류를 두 번 적거나, 필수 칸이 비었거나, 모르는 칸 · 원소가 있으면 읽기 실패다
 */
SW_TEST_CASE( GameSettingsTest, RepeatedMissingAndUnknownNamesAreRefused )
{
    sw::GameSettings settings;
    SW_EXPECT_LOG( "Xml.ParseError" );  // 문서 파서가 같은 이름의 속성 둘을 거절한다 — 뒤 값이 앞 값을 덮지 않는다
    SW_EXPECT_LOG( "Xml.ParseFailed" ); // 읽기 묶음이 어느 설정인지를 더해 알린다
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" startMap=\"game/probe/maps/other.scene.xml\" defaultLanguage=\"ko_kr\" />", "probe" ) );
    SW_EXPECT_LOG( "GameSettings.GameSettingsRequiredDataTypeAppears" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\">"
                                                    "<RequiredData type=\"items\" pack=\"common\"/><RequiredData type=\"items\" pack=\"game\"/>"
                                                    "</GameSettings>",
                                                    "probe" ) );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings startMap=\"\" defaultLanguage=\"ko_kr\" />", "probe" ) );
    SW_EXPECT_LOG( "XMLFields.UnknownField" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\" startMpa=\"typo\" />", "probe" ) );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\"><titleScene>game/probe/maps/title.scene.xml</titleScene></GameSettings>", "probe" ) );
}

/**
 * @brief [GameSettingsTest] 읽은 설정을 칸 쓰기로 적어 다시 읽으면 같은 값이다(경로 · 초 · 이름 목록 칸 포함)
 */
SW_TEST_CASE( GameSettingsTest, WrittenValuesRoundTrip )
{
    sw::GameSettings read;
    SW_REQUIRE_TRUE( read.loadFromDetachedText( "<GameSettings startMap=\"game/probe/maps/start.scene.xml\" defaultLanguage=\"ko_kr\" gameFeatures=\"Alpha, Beta\" onlineHubReconnect=\"30\" minSessionKickVote=\"2\" />", "probe" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), read._listGameFeature.size() );
    SW_EXPECT_TRUE( read._listGameFeature[1] == sw::hashed_string( "Beta" ) );

    sw::XMLDocument document;
    sw::XMLFields::writeProperties( document.appendRoot( "GameSettings" ), read );
    sw::GameSettings again;
    SW_REQUIRE_TRUE( again.loadFromDetachedText( document.getRoot().toString(), "round trip" ) );
    SW_EXPECT_EQUAL( read._startMap.get(), again._startMap.get() );
    SW_EXPECT_EQUAL( read._defaultLanguage, again._defaultLanguage );
    SW_EXPECT_TRUE( read._listGameFeature == again._listGameFeature );
    SW_EXPECT_TRUE( read._onlineHubReconnect == again._onlineHubReconnect );
    SW_EXPECT_EQUAL( read._minSessionKickVote, again._minSessionKickVote );
}

/**
 * @brief [GameSettingsTest] 게임 팩을 다시 읽으면 gamesettings 파일을 다시 읽지 않고 쥐어 둔 것을 베낀다 — 앞에서 고친 값은 남지 않는다
 * @details 게임 인스턴스가 다시 설 때마다 같은 파일을 읽던 자리다. "다시 읽지 않았다" 는 공유 캐시의 실패(miss) 수로 본다.
 */
SW_TEST_CASE( GameSettingsTest, PackSettingsAreReadOnceAndCopied )
{
    sw::GamePack first;
    SW_REQUIRE_TRUE( sw::PropertyTestUtil::applyText( first, "_packRoot", "game" ) );
    SW_REQUIRE_TRUE( first.load() );
    const sw::CacheStatsCounters* const pStats = sw::CacheStatsHandleTestAccess::getCounters( sw::CacheStats::getOrCreate( "GameSettingsRead" ) );
    SW_REQUIRE_TRUE( pStats != nullptr );
    const uint64 missCount = pStats->getMissCount();

    const sw::string language    = first._data._defaultLanguage;
    first._data._defaultLanguage = "changed_by_the_instance";

    sw::GamePack second;
    SW_REQUIRE_TRUE( sw::PropertyTestUtil::applyText( second, "_packRoot", "game" ) );
    SW_REQUIRE_TRUE( second.load() );
    SW_EXPECT_EQUAL( missCount, pStats->getMissCount() );
    SW_EXPECT_EQUAL( language, second._data._defaultLanguage );
    SW_EXPECT_TRUE( second._data._startMap.isSet() );
}

/**
 * @brief [GameSettingsTest] 게임 팩을 읽으면 입력 맵 묶음에 미니게임이 적은 맵까지 들고, 쿠킹 · 입력 맵 패널이 설정 파일에서 받는 목록과 같다
 * @details 미니게임 맵은 정의 줄에만 있다 — 등록이 빠지면 쿠킹 검사가 설정 줄만 보고 조용히 지나간다. 사격장 맵으로 등록이 살아 있는지 본다.
 */
SW_TEST_CASE( GameSettingsTest, PackInputMapsIncludeTheMinigames )
{
    sw::GamePack pack;
    SW_REQUIRE_TRUE( sw::PropertyTestUtil::applyText( pack, "_packRoot", "game" ) );
    SW_REQUIRE_TRUE( pack.load() );
    SW_REQUIRE_FALSE( pack._data._listInputMap.empty() );
    SW_EXPECT_EQUAL( sw::string( "common/input/common.input.xml" ), pack._data._listInputMap.front().str() );
    SW_EXPECT_TRUE( sw::VectorUtil::contains( pack._data._listInputMap, sw::AssetID{ "game/input/shooter_3d/shooter.input.xml" } ) );

    sw::string settingsPath;
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeTypePath( "game", sw::constant::path::kGameSettingsType, settingsPath ).has_value() );
    sw::vector<sw::AssetID> listFromFile;
    SW_REQUIRE_TRUE( sw::InputMapSourceList::collectAssets( sw::AssetID{ settingsPath }, listFromFile ) );
    SW_EXPECT_TRUE( pack._data._listInputMap == listFromFile );
}

SW_TEST_FILE_END()
