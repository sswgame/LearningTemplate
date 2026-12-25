#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/System/Config/PackEngineSettings.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGameSettings )

// GameSettingsTest — 공용 팩에서 읽는 필수 데이터(<RequiredData kind pack>)와 그 자리 규칙, 엔진이 읽는 `<Engine>` 요소는 건너뛰기(nogpu).

/**
 * @brief [GameSettingsTest] <RequiredData> 는 종류마다 팩을 적고, 자리는 그 팩 안의 등록 줄 규칙이다(공용 팩의 아이템 · 외형)
 */
SW_TEST_CASE( GameSettingsTest, RequiredDataNamesThePackOfAKind )
{
    sw::GameSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( R"(<GameSettings>
  <startMap>game/maps/test/start.scene.xml</startMap>
  <defaultLanguage>ko_kr</defaultLanguage>
  <RequiredData kind="items" pack="common"/>
  <RequiredData kind="appearance" pack="common"/>
</GameSettings>)",
                                                    "GameSettingsTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), settings._mapRequiredDataPack.size() );
    SW_EXPECT_EQUAL( sw::string( "common" ), settings._mapRequiredDataPack.at( "items" ) );

    sw::string path;
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeKindPath( "common", "items", path ) );
    SW_EXPECT_EQUAL( sw::string( "common/definitions/catalogs/common.items.xml" ), path );
    SW_REQUIRE_TRUE( sw::GamePackDataUtil::tryMakeKindPath( "common", "appearance", path ) );
    SW_EXPECT_EQUAL( sw::string( "common/definitions/appearance" ), path );
}

/**
 * @brief [GameSettingsTest] 게임 팩의 <Depends> 로 닿은 공용 팩의 종류는 게임 팩 기준으로 풀리지 않는다 — 쿠커가 공용 팩에서는 <RequiredData> 줄만 굽기 때문이다
 */
SW_TEST_CASE( GameSettingsTest, SharedPackKindThroughDependsIsRefused )
{
    sw::string                 path;
    const sw::expected<void> found = sw::GamePackDataUtil::tryMakeKindPath( "game", "items", path ); // 게임 팩은 <Depends pack="common"/>, items 는 common 매니페스트의 줄
    SW_REQUIRE_FALSE( found.has_value() );
    SW_EXPECT_TRUE( found.error().message().find( "<RequiredData kind pack>" ) != sw::string_view::npos );
    SW_EXPECT_EQUAL( sw::string_view( "items, common" ), found.error().detail() );
    SW_EXPECT_TRUE( path.empty() );
}

/**
 * @brief [GameSettingsTest] 같은 파일의 `<Engine>` 요소는 `PackEngineSettings` 의 것이라 `GameSettings` 는 건너뛰고 자기 칸만 읽는다
 */
SW_TEST_CASE( GameSettingsTest, SkipsTheEngineElement )
{
    const sw::string xml = "<GameSettings>"
                           "<Engine _windowTitle=\"Probe Game\" _uiScaleSettings=\"engine/settings/ui_scale.xml\" _uiThemes=\"engine/settings/ui_themes.xml\" _uiOptionsMenu=\"engine/ui/screens/options.ui.xml\" />"
                           "<startMap>game/probe/maps/start.scene.xml</startMap>"
                           "<defaultLanguage>ko_kr</defaultLanguage>"
                           "</GameSettings>";
    sw::GameSettings gameSettings;
    SW_REQUIRE_TRUE( gameSettings.loadFromDetachedText( xml, "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "game/probe/maps/start.scene.xml" ), gameSettings._startMap.get() );

    sw::PackEngineSettings engineSettings;
    SW_REQUIRE_TRUE( engineSettings.loadFromDetachedText( xml, "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "Probe Game" ), engineSettings._windowTitle );
}

/**
 * @brief [GameSettingsTest] 온라인 식별자(지역 · 상품 카탈로그 · 재화 둘 · 순위표 · 상위 줄 수)는 데이터다 — 적지 않으면 비어 있고(코드 기본값이 없다) 쓰는 쪽이 오류로 거절한다
 */
SW_TEST_CASE( GameSettingsTest, OnlineIdentifiersComeFromData )
{
    sw::GameSettings written;
    // 시작 맵 · 기본 언어는 필수 칸이라 두 글 모두 적는다 — 이 테스트는 온라인 칸만 본다.
    SW_REQUIRE_TRUE( written.loadFromDetachedText( "<GameSettings>"
                                                   "<startMap>game/probe/maps/start.scene.xml</startMap>"
                                                   "<defaultLanguage>ko_kr</defaultLanguage>"
                                                   "<onlineRegion>kr</onlineRegion>"
                                                   "<onlineOfferCatalog>game/probe/data/probe.offers.xml</onlineOfferCatalog>"
                                                   "<onlineSoftCurrency>cur.coin</onlineSoftCurrency>"
                                                   "<onlineHardCurrency>cur.star</onlineHardCurrency>"
                                                   "<onlineLeaderboard>probe_board</onlineLeaderboard>"
                                                   "<onlineLeaderboardTopCount>7</onlineLeaderboardTopCount>"
                                                   "</GameSettings>",
                                                   "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "kr" ), written._onlineRegion );
    SW_EXPECT_EQUAL( sw::string( "game/probe/data/probe.offers.xml" ), written._onlineOfferCatalog.get() );
    SW_EXPECT_EQUAL( sw::string( "cur.coin" ), written._onlineSoftCurrency );
    SW_EXPECT_EQUAL( sw::string( "cur.star" ), written._onlineHardCurrency );
    SW_EXPECT_EQUAL( sw::string( "probe_board" ), written._onlineLeaderboard );
    SW_EXPECT_EQUAL( 7, written._onlineLeaderboardTopCount );

    sw::GameSettings bare;
    SW_REQUIRE_TRUE( bare.loadFromDetachedText( "<GameSettings>"
                                                "<startMap>game/probe/maps/start.scene.xml</startMap>"
                                                "<defaultLanguage>ko_kr</defaultLanguage>"
                                                "</GameSettings>",
                                                "probe" ) );
    SW_EXPECT_TRUE( bare._onlineRegion.empty() && bare._onlineSoftCurrency.empty() && bare._onlineHardCurrency.empty() && bare._onlineLeaderboard.empty() );
    SW_EXPECT_FALSE( bare._onlineOfferCatalog.isSet() );
    SW_EXPECT_EQUAL( 0, bare._onlineLeaderboardTopCount );
}

/**
 * @brief [GameSettingsTest] 같은 칸을 두 번 적으면 읽기 실패다 — 뒤 값이 앞 값을 덮거나(시작 맵) 앞 목록을 비우지(게임 기능) 않는다
 */
SW_TEST_CASE( GameSettingsTest, RepeatedElementIsRefused )
{
    sw::GameSettings settings;
    SW_EXPECT_LOG( "GameSettings.GameSettingsElementRepeated" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings>"
                                                    "<startMap>game/probe/maps/start.scene.xml</startMap>"
                                                    "<startMap>game/probe/maps/other.scene.xml</startMap>"
                                                    "<defaultLanguage>ko_kr</defaultLanguage>"
                                                    "</GameSettings>",
                                                    "probe" ) );
    SW_EXPECT_LOG( "GameSettings.GameSettingsElementRepeated" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings>"
                                                    "<startMap>game/probe/maps/start.scene.xml</startMap>"
                                                    "<defaultLanguage>ko_kr</defaultLanguage>"
                                                    "<gameFeatures><item>Alpha</item></gameFeatures>"
                                                    "<gameFeatures><item>Beta</item></gameFeatures>"
                                                    "</GameSettings>",
                                                    "probe" ) );
}

SW_TEST_FILE_END()

