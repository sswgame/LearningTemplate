// PackEngineSettings — 팩 gamesettings.xml 의 `<Engine>` 요소(엔진이 읽는 게임별 설정): 칸 읽기 · 엔진 기본과의 해석, 틀린 요소 거절,
// 저장소의 모든 게임 팩이 읽히는지, 기동이 활성 팩의 설정을 서비스 표에 두는지(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Config/PackEngineSettings.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Reflection/TypeInfo.h"
#include "Engine/Serialization/Compose/AssetRemap.h"
#include "Engine/Serialization/Compose/AssetTags.h"

/**
 * @brief [PackEngineSettingsTest] `<Engine>` 요소의 칸을 읽고, 적지 않은 경로 칸은 "없음" 으로 남으며, 팩이 적지 않은 UI 규칙은 엔진의 값이다
 */
SW_TEST_CASE( PackEngineSettingsTest, ReadsTheEngineElement )
{
    const sw::string       xml = "<GameSettings>"
                                 "<Engine _windowTitle=\"Probe Game\" _bUIPauseMenu=\"true\">"
                                 "<_mapUserSettingDefault><entry key=\"gameplay.fieldOfView\">80</entry></_mapUserSettingDefault>"
                                 "</Engine>"
                                 "<startMap>game/probe/maps/start.scene.xml</startMap>"
                                 "</GameSettings>";
    sw::PackEngineSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( xml, "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "Probe Game" ), settings._windowTitle );
    SW_EXPECT_TRUE( settings._bUIPauseMenu );
    SW_EXPECT_EQUAL( sw::string( "80" ), settings._mapUserSettingDefault["gameplay.fieldOfView"] );
    SW_EXPECT_TRUE( settings._listRequiredRenderFeature.empty() );
    SW_EXPECT_FALSE( settings._uiThemes.isSet() );

    // 팩은 파이프라인 파일이 아니라 렌더 기능을 요구한다(계열은 엔진 렌더 설정의 몫).
    sw::PackEngineSettings withDecals;
    SW_REQUIRE_TRUE( withDecals.loadFromDetachedText(
        "<GameSettings><Engine _windowTitle=\"T\"><_listRequiredRenderFeature><item>DBufferDecal</item></_listRequiredRenderFeature></Engine></GameSettings>", "probe" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), withDecals._listRequiredRenderFeature.size() );
    SW_EXPECT_TRUE( withDecals._listRequiredRenderFeature[0] == sw::RenderPipelineFeature::DBufferDecal );

    // 팩이 적지 않은 UI 규칙은 엔진의 값이다 — 적으면 팩의 값이다.
    sw::PackEngineSettings withThemes;
    SW_REQUIRE_TRUE( withThemes.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\" _uiThemes=\"engine/ui/uithemes.xml\" /></GameSettings>", "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "engine/ui/uithemes.xml" ), sw::PackEngineSettings::resolve( settings._uiThemes, withThemes._uiThemes ) ); // 팩이 없다 → 엔진
    SW_EXPECT_EQUAL( sw::string( "engine/ui/uithemes.xml" ), sw::PackEngineSettings::resolve( withThemes._uiThemes, settings._uiThemes ) ); // 팩이 있다 → 엔진 쪽은 보지 않는다
}

/**
 * @brief [PackEngineSettingsTest] 차례는 엔진 기본 → 팩 → 플랫폼이다. 팩이 고른 경로도 읽을 때 경로 교체 표의 플랫폼 줄이 바꾼다(팩 칸이 플랫폼 층을 가리지 않는다)
 */
SW_TEST_CASE( PackEngineSettingsTest, PlatformRemapAppliesOverThePackValue )
{
    sw::PackEngineSettings engineOnly;
    SW_REQUIRE_TRUE( engineOnly.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\" /></GameSettings>", "engine only" ) );
    sw::PackEngineSettings pack;
    SW_REQUIRE_TRUE( pack.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\" _uiThemes=\"engine/ui/uithemes.xml\" /></GameSettings>", "pack" ) );
    const sw::string& chosen = sw::PackEngineSettings::resolve( pack._uiThemes, engineOnly._uiThemes );
    SW_REQUIRE_EQUAL( sw::string( "engine/ui/uithemes.xml" ), chosen );

    SW_REQUIRE_TRUE( sw::AssetRemap::loadFromDetachedText( "<AssetRemap><Remap id=\"engine/ui/uithemes.xml\" when=\"platform.android\" to=\"engine/ui/uithemes.android.xml\" /></AssetRemap>", "test" ) );
    sw::AssetTags&  tags = sw::engine::getSubsystem<sw::AssetTags>();
    sw::AssetTagSet android;
    android.add( "platform.android" );
    const sw::AssetTagSet previous = tags.exchange( android );
    sw::string            remapped;
    const bool            bAndroidRemapped = sw::AssetRemap::resolve( chosen, remapped );
    sw::AssetTagSet       windows;
    windows.add( "platform.windows" );
    (void)tags.exchange( windows );
    sw::string ignored;
    const bool bWindowsRemapped = sw::AssetRemap::resolve( chosen, ignored );
    (void)tags.exchange( previous );
    sw::AssetRemap::clear();

    SW_EXPECT_TRUE( bAndroidRemapped );
    SW_EXPECT_EQUAL( sw::string( "engine/ui/uithemes.android.xml" ), remapped );
    SW_EXPECT_FALSE( bWindowsRemapped );
}

/**
 * @brief [PackEngineSettingsTest] 요소가 없거나, 창 제목이 빠졌거나, 모르는 칸이 있거나, 경로 칸이 없는 파일을 가리키면 읽기 실패다(대신 쓸 값이 없다)
 */
SW_TEST_CASE( PackEngineSettingsTest, RejectsIncompleteOrUnknownSettings )
{
    sw::PackEngineSettings settings;
    SW_EXPECT_LOG( "PackSettings.ElementMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings><startMap>x</startMap></GameSettings>", "no element" ) );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<Settings><Engine _windowTitle=\"T\" /></Settings>", "wrong root" ) );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings><Engine _bUIPauseMenu=\"true\" /></GameSettings>", "no title" ) );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\" _windowTitel=\"typo\" /></GameSettings>", "unknown key" ) );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\" _renderPipeline=\"engine/pipeline/forwardpipeline.xml\" /></GameSettings>", "pipeline file" ) ); // 팩은 파일을 고르지 못한다
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\"><_listRequiredRenderFeature><item>DBuferDecal</item></_listRequiredRenderFeature></Engine></GameSettings>", "feature typo" ) );
    SW_EXPECT_LOG( "PackSettings.FileMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\" _uiThemes=\"game/probe/data/missing.uithemes.xml\" /></GameSettings>", "missing file" ) );
}

/**
 * @brief [PackEngineSettingsTest] 모든 게임 프리셋(`Config/Game` 의 JSON)의 팩이 `<Engine>` 요소를 읽힌다 — 창 제목이 있고 경로 칸이 가리키는 파일이 있다
 * @details 활성 게임만이 아니라 저장소의 모든 팩을 낱개 파일로 본다(배포본은 베이크한 게임의 팩만 싣고, 테스트를 짓지 않는다).
 */
SW_TEST_CASE( PackEngineSettingsTest, EveryGamePackHasReadableEngineSettings )
{
    const sw::AbsolutePath       presetFolder = sw::ProcessRoots::get()._project.join( "Config/Game" );
    sw::vector<sw::AbsolutePath> listPreset;
    SW_REQUIRE_TRUE( sw::FileUtil::collectFiles( presetFolder, ".json", listPreset, sw::ScanDepth::TopOnly ) );
    SW_REQUIRE_TRUE( listPreset.empty() == false );
    for ( const sw::AbsolutePath& presetPath : listPreset )
    {
        sw::GameConfig preset;
        SW_REQUIRE_TRUE_MSG( sw::ConfigSubsystem::readConfigFile( preset, presetPath ) == sw::ReadResult::Read, presetPath.c_str() );
        sw::PackEngineSettings settings;
        SW_EXPECT_TRUE_MSG( settings.loadFromPack( preset._packRoot ), presetPath.c_str() );
        SW_EXPECT_TRUE_MSG( settings._windowTitle.empty() == false, presetPath.c_str() );
    }
}

/**
 * @brief [PackEngineSettingsTest] 기동이 활성 팩의 `<Engine>` 요소를 읽어 서비스 표에 둔다(앱과 같은 기동 단계)
 */
SW_TEST_CASE( PackEngineSettingsTest, StartupBindsTheActivePackSettings )
{
    const sw::PackEngineSettings& settings = sw::engine::getSubsystem<sw::PackEngineSettings>();
    SW_EXPECT_TRUE( settings._windowTitle.empty() == false );
}
