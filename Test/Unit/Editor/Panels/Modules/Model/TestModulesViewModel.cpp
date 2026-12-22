#include "pch.h"

#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Commands/Diagnostics/EditorModuleDetail.h"
#include "Editor/Panels/Modules/Model/ModulesViewModel.h"

#include "Engine/Localization/LocalizedText.h"

#include "sw/config/ConfigConstants.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestModulesViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /**
     * @brief 빈 폴더의 카탈로그를 읽습니다. 프로젝트 + 켜진 키트 둘(`Game_Child` 가 `Game_Base` 에 의존) + 기본 꺼짐 + 다른 플랫폼 전용입니다.
     * @details 프로젝트 매니페스트 쓰기는 `applyPendingTo` 로 케이스 폴더에만 한다. `applyPending` 은 소스 트리를 고치므로 부르지 않는다.
     */
    struct ModulesViewModelTest
    {
        AbsolutePath     _folder;
        ModulesViewModel _model;

        ModulesViewModelTest()
            : _folder{ test::makeScratchPath( "Modules" ) }
            , _model{}
        {
            SW_EXPECT_TRUE( FileUtil::ensureFolderExists( _folder ).has_value() );
            fixed_string<constant::buffer::kMax128> excludeHere;
            formatTruncated( excludeHere, R"(, "_listExcludedPlatform": [ "%#" ])", build::kPlatformName );
            writeManifest( config::kTargetGameModule, "Game", "" );
            writeManifest( "Game_Base", "Kit", "" );
            writeManifest( "Game_Child", "Kit", R"(, "_listDependency": [ { "_name": "Game_Base" } ])" );
            writeManifest( "Game_Off", "Kit", R"(, "_bEnabledByDefault": false)" );
            writeManifest( "Game_OtherPlatform", "Kit", excludeHere.c_str() );
            _model.reloadFrom( _folder );
            SW_EXPECT_TRUE_MSG( _model.getLoadError().empty(), _model.getLoadError().c_str() );
        }

        static string makeManifestText( const utf8* pName, const utf8* pKind, const utf8* pExtra )
        {
            StringBuilder<constant::buffer::kMax512> textBuilder;
            textBuilder.appendFormat( "{ \"_name\": \"%#\", \"_version\": \"1.0.0\", \"_kind\": \"%#\", \"_listConfiguration\": [ \"Dev\" ], \"_listTarget\": [ \"Client\", \"Server\" ]%# }",
                                      pName, pKind, pExtra );
            return string( textBuilder.view() );
        }

        void writeManifest( const utf8* pName, const utf8* pKind, const utf8* pExtra ) const
        {
            fixed_string<constant::buffer::kMax256> fileName;
            formatTruncated( fileName, "%#%#", pName, ModuleCatalog::kManifestExtension );
            const AbsolutePath path = _folder.join( fileName );
            SW_EXPECT_TRUE( FileUtil::writeFile( path, makeManifestText( pName, pKind, pExtra ) ).has_value() );
        }
    };
} // namespace

SW_TEST_CASE_F( ModulesViewModelTest, ReloadResolvesTheCatalog )
{
    SW_EXPECT_EQUAL( size_t{ 5 }, _model.getCatalog().getManifestCount() );
    SW_EXPECT_TRUE( _model.getResolution().isActive( "Game_Base" ) );
    SW_EXPECT_TRUE( _model.getResolution().isActive( "Game_Child" ) );
    SW_EXPECT_FALSE( _model.getResolution().isActive( "Game_Off" ) );
}

SW_TEST_CASE_F( ModulesViewModelTest, InactiveReasonExplainsOffModulesOnly )
{
    SW_EXPECT_TRUE( _model.findInactiveReason( "Game_Off" ) == "disabled by default" );
    SW_EXPECT_TRUE( _model.findInactiveReason( "Game_Base" ).empty() );
    SW_EXPECT_TRUE( _model.findInactiveReason( "NoSuchModule" ).empty() );
}

// 결함: 창이 기본 조건(Windows · 양쪽 대상)으로 풀어, 다른 플랫폼에서 실제로 올린 모듈과 다른 켜짐을 보였다(Linux 빌드에서 잡힌다).
SW_TEST_CASE_F( ModulesViewModelTest, ResolvesForTheRunningPlatform )
{
    SW_EXPECT_FALSE( _model.getResolution().isActive( "Game_OtherPlatform" ) );
    SW_EXPECT_TRUE( _model.findInactiveReason( "Game_OtherPlatform" ).find( "not available" ) != string::npos );
}

SW_TEST_CASE_F( ModulesViewModelTest, FiltersMatchKindAndState )
{
    SW_EXPECT_TRUE( _model.isKindVisible( ModuleKind::Game ) );
    _model.setKindFilter( static_cast<int32>( ModuleKind::Kit ) );
    SW_EXPECT_TRUE( _model.isKindVisible( ModuleKind::Kit ) );
    SW_EXPECT_FALSE( _model.isKindVisible( ModuleKind::Game ) );

    const bool bBaseActive = _model.getResolution().isActive( "Game_Base" );
    const bool bOffActive  = _model.getResolution().isActive( "Game_Off" );
    SW_EXPECT_TRUE( _model.matchesStateFilter( bBaseActive ) );
    SW_EXPECT_TRUE( _model.matchesStateFilter( bOffActive ) );
    _model.setStateFilter( ModuleStateFilter::On );
    SW_EXPECT_TRUE( _model.matchesStateFilter( bBaseActive ) );
    SW_EXPECT_FALSE( _model.matchesStateFilter( bOffActive ) );
    _model.setStateFilter( ModuleStateFilter::Off );
    SW_EXPECT_FALSE( _model.matchesStateFilter( bBaseActive ) );
    SW_EXPECT_TRUE( _model.matchesStateFilter( bOffActive ) );
}

SW_TEST_CASE_F( ModulesViewModelTest, SelectedDetailListsDependentsAndDropsGoneModule )
{
    EditorModuleDetail detail;
    SW_EXPECT_FALSE( _model.makeSelectedDetail( detail ) ); // 고른 것이 없다

    _model.selectModule( "Game_Base" );
    SW_REQUIRE_TRUE( _model.makeSelectedDetail( detail ) );
    SW_EXPECT_TRUE( detail._name == "Game_Base" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, detail._listDependent.size() );
    SW_EXPECT_TRUE( detail._listDependent[0] == "Game_Child" );

    _model.selectModule( "NoSuchModule" );
    SW_EXPECT_FALSE( _model.makeSelectedDetail( detail ) );
    SW_EXPECT_TRUE( _model.getSelectedModule().empty() );
}

SW_TEST_CASE_F( ModulesViewModelTest, TogglePreviewsWhatChangesAndCancelCloses )
{
    SW_REQUIRE_TRUE( _model.requestToggle( "Game_Child", false ) );
    SW_EXPECT_TRUE( _model.hasPending() );
    SW_EXPECT_TRUE( _model.getPendingModule() == "Game_Child" );
    SW_EXPECT_FALSE( _model.isPendingEnabled() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, _model.getNewlyInactive().size() );
    SW_EXPECT_TRUE( _model.getNewlyInactive()[0]._name == "Game_Child" );
    SW_EXPECT_TRUE( _model.getNewlyActive().empty() );

    _model.cancelPending();
    SW_EXPECT_FALSE( _model.hasPending() );
    SW_EXPECT_FALSE( _model.hasChangedSinceStart() );

    SW_REQUIRE_TRUE( _model.requestToggle( "Game_Off", true ) );
    SW_EXPECT_TRUE( _model.isPendingEnabled() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, _model.getNewlyActive().size() );
    SW_EXPECT_TRUE( _model.getNewlyActive()[0] == "Game_Off" );
    SW_EXPECT_TRUE( _model.getNewlyInactive().empty() );
}

SW_TEST_CASE_F( ModulesViewModelTest, ToggleThatBreaksTheGraphDoesNotAsk )
{
    SW_EXPECT_LOG( "ModulesPanel.ModulesTurningBreaksModule" );
    SW_EXPECT_FALSE( _model.requestToggle( "Game_Base", false ) ); // 켜진 Game_Child 가 의존한다
    SW_EXPECT_FALSE( _model.hasPending() );
}

SW_TEST_CASE_F( ModulesViewModelTest, ApplyWritesOnlyNonDefaultOverrides )
{
    const AbsolutePath path = test::makeScratchPath( "Project.module.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, makeManifestText( "Project", "Game", "" ) ).has_value() );

    SW_REQUIRE_TRUE( _model.requestToggle( "Game_Child", false ) );
    _model.applyPendingTo( path );
    SW_EXPECT_FALSE( _model.hasPending() );
    SW_EXPECT_TRUE( _model.hasChangedSinceStart() );

    string         text;
    ModuleManifest manifest;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    SW_REQUIRE_TRUE( ModuleCatalog::parseManifest( text, {}, manifest ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, manifest._listModuleOverride.size() );
    SW_EXPECT_TRUE( manifest._listModuleOverride[0]._name == "Game_Child" );
    SW_EXPECT_FALSE( manifest._listModuleOverride[0]._bEnabled );

    SW_REQUIRE_TRUE( _model.requestToggle( "Game_Child", true ) ); // 기본과 같아지면 줄을 지운다
    _model.applyPendingTo( path );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    SW_REQUIRE_TRUE( ModuleCatalog::parseManifest( text, {}, manifest ).has_value() );
    SW_EXPECT_TRUE( manifest._listModuleOverride.empty() );
}

SW_TEST_CASE_F( ModulesViewModelTest, ApplyToUnreadableManifestLeavesNoChangeMark )
{
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "ModulesPanel.ModulesProjectManifestCould" );
    SW_REQUIRE_TRUE( _model.requestToggle( "Game_Child", false ) );
    _model.applyPendingTo( test::makeScratchPath( "Missing.module.json" ) );
    SW_EXPECT_FALSE( _model.hasPending() ); // 성공 여부와 관계없이 미리보기를 닫는다
    SW_EXPECT_FALSE( _model.hasChangedSinceStart() );
}

// 결함: 읽기에 실패해도 옛 카탈로그의 해석이 남아, 없는 모듈이 켜진 것으로 보였다.
SW_TEST_CASE_F( ModulesViewModelTest, FailedReloadDropsTheOldResolution )
{
    SW_EXPECT_LOG( "ModulesPanel.ModulesCatalogCouldNot" );
    SW_EXPECT_TRUE( _model.getResolution().isActive( "Game_Base" ) );

    _model.reloadFrom( test::makeScratchPath( "NoSuchFolder" ) );

    SW_EXPECT_FALSE( _model.getLoadError().empty() );
    SW_EXPECT_FALSE( _model.getResolution().isActive( "Game_Base" ) );
    SW_EXPECT_TRUE( _model.getResolution()._listInactive.empty() );
    SW_EXPECT_EQUAL( size_t{ 0 }, _model.getCatalog().getManifestCount() );
}

// 결함: "읽었는가" 를 매니페스트 수로 가려, 빈 폴더는 그리기마다 폴더를 다시 읽었다 — 패널은 `isReady` 가 아닐 때만 요청한다.
SW_TEST_CASE( ModulesViewModelLoadTest, EmptyFolderCountsAsRead )
{
    const AbsolutePath folder = test::makeScratchPath( "Empty" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    ModulesViewModel model;
    SW_EXPECT_FALSE( model.isReady() );
    model.reloadFrom( folder );
    SW_EXPECT_TRUE( model.isReady() );
    SW_EXPECT_TRUE( model.getLoadError().empty() );
    SW_EXPECT_EQUAL( size_t{ 0 }, model.getCatalog().getManifestCount() );
}

SW_TEST_CASE( ModulesViewModelLoadTest, EveryListedKindHasANameAndOnlyEditorAndGameAreLocked )
{
    for ( const ModuleKind kind : ModulesViewModel::kArrKindOrder )
    {
        SW_EXPECT_FALSE( string_view( LocalizedText::findEnum( kind ) ).empty() );
        SW_EXPECT_TRUE( ( kind == ModuleKind::Editor || kind == ModuleKind::Game ) == ModulesViewModel::isLocked( kind ) );
    }
}

SW_TEST_FILE_END()
