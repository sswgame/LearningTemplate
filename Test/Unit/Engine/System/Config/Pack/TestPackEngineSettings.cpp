// PackEngineSettings — 팩 gamesettings.xml 의 `<Engine>` 요소(엔진이 읽는 게임별 설정): 칸 읽기, 틀리거나 빠진 요소 거절,
// 저장소의 모든 게임 팩이 읽히는지, 기동이 활성 팩의 설정을 서비스 표에 두는지(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/Data/Serialization/Compose/AssetRemap.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetRemapTestAccess.h"
#include "Unit/Engine/Data/Serialization/Compose/AssetTagsTestAccess.h"

SW_TEST_FILE_BEGIN( TestPackEngineSettings )

namespace
{
    struct PackEngineSettingsTestInternal
    {
        /** @brief 필수 UI 칸 셋(엔진 판 파일)입니다. 앞에 공백이 있어 다른 속성 뒤에 그대로 잇는다. */
        static constexpr const char* kRequiredUI = " _uiScaleSettings=\"engine/settings/ui_scale.xml\" _uiThemes=\"engine/settings/ui_themes.xml\" _uiOptionsMenu=\"engine/ui/screens/options.ui.xml\"";

        /** @brief `<GameSettings><Engine @p engineAttributes + 필수 UI 칸>@p engineChildren</Engine>@p gameChildren</GameSettings>` 글입니다. */
        static sw::string makeText( sw::string_view engineAttributes, sw::string_view engineChildren = {}, sw::string_view gameChildren = {} )
        {
            sw::string text( "<GameSettings><Engine " );
            text.append( engineAttributes );
            text.append( kRequiredUI );
            text.append( ">" );
            text.append( engineChildren );
            text.append( "</Engine>" );
            text.append( gameChildren );
            text.append( "</GameSettings>" );
            return text;
        }
    };
} // namespace

/**
 * @brief [PackEngineSettingsTest] `<Engine>` 요소의 칸을 읽고, 적지 않은 선택 경로 칸은 "없음" 으로 남는다
 */
SW_TEST_CASE( PackEngineSettingsTest, ReadsTheEngineElement )
{
    using Internal             = PackEngineSettingsTestInternal;
    const sw::string       xml = Internal::makeText( "_windowTitle=\"Probe Game\" _uiPauseMenu=\"engine/ui/screens/pause.ui.xml\"",
                                                     "<_mapUserSettingDefault><entry key=\"gameplay.fieldOfView\">80</entry></_mapUserSettingDefault>",
                                                     "<inputMap path=\"game/probe/data/probe.input.xml\" />" );
    sw::PackEngineSettings settings;
    SW_REQUIRE_TRUE( settings.loadFromDetachedText( xml, "probe" ) );
    SW_EXPECT_EQUAL( sw::string( "Probe Game" ), settings._windowTitle );
    SW_EXPECT_EQUAL( sw::string( "engine/ui/screens/pause.ui.xml" ), settings._uiPauseMenu.get() );
    SW_EXPECT_EQUAL( sw::string( "engine/settings/ui_themes.xml" ), settings._uiThemes.get() );
    SW_EXPECT_EQUAL( sw::string( "80" ), settings._mapUserSettingDefault["gameplay.fieldOfView"] );
    SW_EXPECT_TRUE( settings._listRequiredRenderFeature.empty() );
    SW_EXPECT_FALSE( settings._userSettingsSchema.isSet() );

    // 팩은 파이프라인 파일이 아니라 렌더 기능을 요구한다(계열은 엔진 렌더 설정의 몫).
    sw::PackEngineSettings withDecals;
    SW_REQUIRE_TRUE( withDecals.loadFromDetachedText( Internal::makeText( "_windowTitle=\"T\"", "<_listRequiredRenderFeature><item>DBufferDecal</item></_listRequiredRenderFeature>" ), "probe" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), withDecals._listRequiredRenderFeature.size() );
    SW_EXPECT_TRUE( withDecals._listRequiredRenderFeature[0] == sw::RenderPipelineFeature::DBufferDecal );

    // 일시정지 메뉴를 적지 않은 팩은 메뉴가 없다(엔진 문서로 대신하지 않는다).
    sw::PackEngineSettings noPause;
    SW_REQUIRE_TRUE( noPause.loadFromDetachedText( Internal::makeText( "_windowTitle=\"T\"" ), "probe" ) );
    SW_EXPECT_FALSE( noPause._uiPauseMenu.isSet() );
}

/**
 * @brief [PackEngineSettingsTest] 팩이 고른 경로도 읽을 때 경로 교체 표의 플랫폼 줄이 바꾼다(팩 칸이 플랫폼 층을 가리지 않는다)
 */
SW_TEST_CASE( PackEngineSettingsTest, PlatformRemapAppliesOverThePackValue )
{
    sw::PackEngineSettings pack;
    SW_REQUIRE_TRUE( pack.loadFromDetachedText( PackEngineSettingsTestInternal::makeText( "_windowTitle=\"T\"" ), "pack" ) );
    const sw::string& chosen = pack._uiThemes.get();
    SW_REQUIRE_EQUAL( sw::string( "engine/settings/ui_themes.xml" ), chosen );

    SW_REQUIRE_TRUE( sw::AssetRemapTestAccess::loadFromDetachedText( "<AssetRemap><Remap id=\"engine/settings/ui_themes.xml\" when=\"platform.android\" to=\"engine/ui/ui_themes.android.xml\" /></AssetRemap>", "test" ) );
    sw::AssetTags&  tags = sw::engine::EngineScopeUtil::getSubsystem<sw::AssetTags>();
    sw::AssetTagSet android;
    android.add( "platform.android" );
    const sw::AssetTagSet previous = sw::AssetTagsTestAccess::exchange( tags, android );
    sw::string            remapped;
    const bool            bAndroidRemapped = sw::AssetRemap::tryResolve( chosen, remapped );
    sw::AssetTagSet       windows;
    windows.add( "platform.windows" );
    (void)sw::AssetTagsTestAccess::exchange( tags, windows );
    sw::string ignored;
    const bool bWindowsRemapped = sw::AssetRemap::tryResolve( chosen, ignored );
    (void)sw::AssetTagsTestAccess::exchange( tags, previous );
    sw::AssetRemap::clear();

    SW_EXPECT_TRUE( bAndroidRemapped );
    SW_EXPECT_EQUAL( sw::string( "engine/ui/ui_themes.android.xml" ), remapped );
    SW_EXPECT_FALSE( bWindowsRemapped );
}

/**
 * @brief [PackEngineSettingsTest] 요소가 없거나, 창 제목 · UI 규칙 파일이 빠졌거나, 모르는 칸이 있거나, 경로 칸이 없는 파일을 가리키면 읽기 실패다(대신 쓸 값이 없다)
 */
SW_TEST_CASE( PackEngineSettingsTest, RejectsIncompleteOrUnknownSettings )
{
    using Internal = PackEngineSettingsTestInternal;
    sw::PackEngineSettings settings;
    SW_EXPECT_LOG( "PackSettings.ElementMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings startMap=\"x\" />", "no element" ) );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<Settings><Engine _windowTitle=\"T\" /></Settings>", "wrong root" ) );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( Internal::makeText( "_uiPauseMenu=\"engine/ui/screens/pause.ui.xml\"" ), "no title" ) );
    // UI 규칙 파일은 팩이 적는다 — 빠지면 엔진 파일로 대신하지 않고 로드 오류다.
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( "<GameSettings><Engine _windowTitle=\"T\" _uiScaleSettings=\"engine/settings/ui_scale.xml\" _uiOptionsMenu=\"engine/ui/screens/options.ui.xml\" /></GameSettings>", "no themes" ) );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( Internal::makeText( "_windowTitle=\"T\" _windowTitel=\"typo\"" ), "unknown key" ) );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( Internal::makeText( "_windowTitle=\"T\" _bUIPauseMenu=\"true\"" ), "old pause switch" ) );                               // 일시정지 메뉴는 문서 칸 하나로 켠다
    SW_EXPECT_FALSE( settings.loadFromDetachedText( Internal::makeText( "_windowTitle=\"T\" _renderPipeline=\"engine/pipelines/forward/forward_pipeline.xml\"" ), "pipeline file" ) ); // 팩은 파일을 고르지 못한다
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( Internal::makeText( "_windowTitle=\"T\"", "<_listRequiredRenderFeature><item>DBuferDecal</item></_listRequiredRenderFeature>" ), "feature typo" ) );
    SW_EXPECT_LOG( "PackSettings.FileMissing" );
    SW_EXPECT_FALSE( settings.loadFromDetachedText( Internal::makeText( "_windowTitle=\"T\" _uiPauseMenu=\"game/probe/data/missing.pause.ui.xml\"" ), "missing file" ) );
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
    const sw::PackEngineSettings& settings = sw::engine::EngineScopeUtil::getSubsystem<sw::PackEngineSettings>();
    SW_EXPECT_TRUE( settings._windowTitle.empty() == false );
}

SW_TEST_FILE_END()
