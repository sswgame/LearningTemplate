#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Commands/Diagnostics/EditorModuleDetail.h"
#include "Editor/Panels/Config/Modules/Model/ModulesViewModel.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include "sw/config/ConfigConstants.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/System/Module/ModuleCatalogTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestModulesViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ModulesViewModelTestAccess @brief `ModulesViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModulesViewModelTestAccess
    {
        static constexpr const utf8* kShownRebuildCountField = "_shownRebuildCount";
        static constexpr const utf8* kFindInactiveReason = "findInactiveReason";
        static constexpr const utf8* kMatchesStateFilter = "matchesStateFilter";
        static constexpr const utf8* kShowPreview = "showPreview";
        static constexpr const utf8* kApplyPendingTo = "applyPendingTo";

        static uint32 getShownRebuildCount( const ModulesViewModel& self ) { return test::ReflectedFieldRead::read<uint32>( self, kShownRebuildCountField ); }
        static string findInactiveReason( const ModulesViewModel& self, const string& name ) { return test::ReflectedMethod<string( const string& )>::call( self, kFindInactiveReason, name ); }
        static bool   matchesStateFilter( const ModulesViewModel& self, bool bActive ) { return test::ReflectedMethod<bool( bool )>::call( self, kMatchesStateFilter, bActive ); }
        static void   showPreview( ModulesViewModel& self, const string& moduleName, bool bEnabled, const ModuleCatalog& after ) { test::ReflectedMethod<void( const string&, bool, const ModuleCatalog& )>::call( self, kShowPreview, moduleName, bEnabled, after ); }
        static void   applyPendingTo( ModulesViewModel& self, const AbsolutePath& path ) { test::ReflectedMethod<void( const AbsolutePath& )>::call( self, kApplyPendingTo, path ); }
    };

    /**
     * @brief 모듈 표 글을 읽습니다. 프로젝트 + 켜진 키트 둘(`Game_Child` 가 `Game_Base` 에 의존) + 기본 꺼짐입니다.
     * @details 프로젝트 매니페스트 쓰기는 `applyPendingTo` 로 케이스 폴더에만 한다. `applyPending` 은 소스 트리를 고치므로 부르지 않는다.
     *          미리보기는 생성기를 돌리지 않고 바꾼 뒤의 표를 `showPreview` 에 넘긴다(해석 규칙은 `test_build_steps.py` 가 본다).
     */
    struct ModulesViewModelTest
    {
        ModulesViewModel _model;

        ModulesViewModelTest()
            : _model{}
        {
            _model.applyModuleTable( makeTableText( true, false ) );
            SW_EXPECT_TRUE_MSG( _model.getLoadError().empty(), _model.getLoadError().c_str() );
        }

        static string makeTableText( bool bChildOn, bool bOffOn )
        {
            const utf8*                               pChildReason = bChildOn ? "" : "disabled by the project";
            const utf8*                               pOffReason   = bOffOn ? "" : "disabled by default";
            StringBuilder<constant::buffer::kMax1024> table;
            table.appendFormat( "module\t%#\tGame\t1.0.0\t1\t-\t\t\t\t\n", config::kTargetGameModule );
            table.appendFormat( "module\tGame_Base\tKit\t1.0.0\t1\t-\t\t\t\t\n" );
            table.appendFormat( "module\tGame_Child\tKit\t1.0.0\t1\t-\tGame_Base\t%#\t%#\t\n", pChildReason, pChildReason );
            table.appendFormat( "module\tGame_Off\tKit\t1.0.0\t0\t-\t\t%#\t%#\t\n", pOffReason, pOffReason );
            return table.toString();
        }

        void preview( const string& moduleName, bool bEnabled )
        {
            ModuleCatalog after;
            const bool    bChildOn = moduleName != "Game_Child" || bEnabled;
            const bool    bOffOn   = moduleName == "Game_Off" && bEnabled;
            SW_REQUIRE_TRUE( after.parseTable( makeTableText( bChildOn, bOffOn ), {} ).has_value() );
            ModulesViewModelTestAccess::showPreview( _model, moduleName, bEnabled, after );
        }
    };
} // namespace

SW_TEST_CASE_F( ModulesViewModelTest, ReloadSelectsFromTheTable )
{
    SW_EXPECT_EQUAL( size_t{ 4 }, ModuleCatalogTestAccess::getManifestCount( _model.getCatalog() ) );
    SW_EXPECT_TRUE( _model.getResolution().isActive( "Game_Base" ) );
    SW_EXPECT_TRUE( _model.getResolution().isActive( "Game_Child" ) );
    SW_EXPECT_FALSE( _model.getResolution().isActive( "Game_Off" ) );
}

SW_TEST_CASE_F( ModulesViewModelTest, InactiveReasonExplainsOffModulesOnly )
{
    SW_EXPECT_TRUE( ModulesViewModelTestAccess::findInactiveReason( _model, "Game_Off" ) == "disabled by default" );
    SW_EXPECT_TRUE( ModulesViewModelTestAccess::findInactiveReason( _model, "Game_Base" ).empty() );
    SW_EXPECT_TRUE( ModulesViewModelTestAccess::findInactiveReason( _model, "NoSuchModule" ).empty() );
}

SW_TEST_CASE_F( ModulesViewModelTest, FiltersMatchTypeAndState )
{
    SW_EXPECT_TRUE( _model.isTypeVisible( ModuleType::Game ) );
    _model.setTypeFilter( static_cast<int32>( ModuleType::Kit ) );
    SW_EXPECT_TRUE( _model.isTypeVisible( ModuleType::Kit ) );
    SW_EXPECT_FALSE( _model.isTypeVisible( ModuleType::Game ) );

    const bool bBaseActive = _model.getResolution().isActive( "Game_Base" );
    const bool bOffActive  = _model.getResolution().isActive( "Game_Off" );
    SW_EXPECT_TRUE( ModulesViewModelTestAccess::matchesStateFilter( _model, bBaseActive ) );
    SW_EXPECT_TRUE( ModulesViewModelTestAccess::matchesStateFilter( _model, bOffActive ) );
    _model.setStateFilter( ModuleStateFilter::On );
    SW_EXPECT_TRUE( ModulesViewModelTestAccess::matchesStateFilter( _model, bBaseActive ) );
    SW_EXPECT_FALSE( ModulesViewModelTestAccess::matchesStateFilter( _model, bOffActive ) );
    _model.setStateFilter( ModuleStateFilter::Off );
    SW_EXPECT_FALSE( ModulesViewModelTestAccess::matchesStateFilter( _model, bBaseActive ) );
    SW_EXPECT_TRUE( ModulesViewModelTestAccess::matchesStateFilter( _model, bOffActive ) );
}

SW_TEST_CASE_F( ModulesViewModelTest, ShownRowsRebuildOnlyWhenFiltersOrRowsChange )
{
    uint32 kitIndex = 0;
    while ( ModulesViewModel::kArrTypeOrder[kitIndex] != ModuleType::Kit )
    {
        ++kitIndex;
    }
    SW_EXPECT_EQUAL( size_t{ 3 }, _model.syncShownRows( kitIndex, "" ).size() );
    (void)_model.syncShownRows( kitIndex, "" );
    SW_EXPECT_EQUAL( 1u, ModulesViewModelTestAccess::getShownRebuildCount( _model ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, _model.syncShownRows( kitIndex, "Child" ).size() );
    _model.setStateFilter( ModuleStateFilter::Off );
    SW_EXPECT_TRUE( _model.syncShownRows( kitIndex, "Child" ).empty() );
    _model.applyModuleTable( makeTableText( false, false ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, _model.syncShownRows( kitIndex, "Child" ).size() );
    SW_EXPECT_EQUAL( 4u, ModulesViewModelTestAccess::getShownRebuildCount( _model ) );
}

SW_TEST_CASE_F( ModulesViewModelTest, SelectedDetailListsDependentsAndDropsGoneModule )
{
    EditorModuleDetail detail;
    SW_EXPECT_FALSE( _model.tryMakeSelectedDetail( detail ) ); // 고른 것이 없다

    _model.selectModule( "Game_Base" );
    SW_REQUIRE_TRUE( _model.tryMakeSelectedDetail( detail ) );
    SW_EXPECT_TRUE( detail._name == "Game_Base" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, detail._listDependent.size() );
    SW_EXPECT_TRUE( detail._listDependent[0] == "Game_Child" );

    _model.selectModule( "NoSuchModule" );
    SW_EXPECT_FALSE( _model.tryMakeSelectedDetail( detail ) );
    SW_EXPECT_TRUE( _model.getSelectedModule().empty() );
}

SW_TEST_CASE_F( ModulesViewModelTest, TogglePreviewsWhatChangesAndCancelCloses )
{
    preview( "Game_Child", false );
    SW_EXPECT_TRUE( _model.hasPending() );
    SW_EXPECT_TRUE( _model.getPendingModule() == "Game_Child" );
    SW_EXPECT_FALSE( _model.isPendingEnabled() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, _model.getNewlyInactive().size() );
    SW_EXPECT_TRUE( _model.getNewlyInactive()[0]._name == "Game_Child" );
    SW_EXPECT_TRUE( _model.getNewlyActive().empty() );

    _model.cancelPending();
    SW_EXPECT_FALSE( _model.hasPending() );
    SW_EXPECT_FALSE( _model.hasChangedSinceStart() );

    preview( "Game_Off", true );
    SW_EXPECT_TRUE( _model.isPendingEnabled() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, _model.getNewlyActive().size() );
    SW_EXPECT_TRUE( _model.getNewlyActive()[0] == "Game_Off" );
    SW_EXPECT_TRUE( _model.getNewlyInactive().empty() );
}

// 표에 `resolve` 줄이 없으면(정적 구성 · 손상) 묻지 않는다.
SW_TEST_CASE_F( ModulesViewModelTest, ToggleWithoutAResolveCommandDoesNotAsk )
{
    SW_EXPECT_LOG( "ModulesPanel.ModulesTurningBreaksModule" );
    SW_EXPECT_FALSE( _model.requestToggle( "Game_Base", false ) );
    SW_EXPECT_FALSE( _model.hasPending() );
}

SW_TEST_CASE_F( ModulesViewModelTest, ApplyWritesOnlyNonDefaultOverrides )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "Project.module.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, string_view( R"({ "_name": "Project" })" ) ).has_value() );

    preview( "Game_Child", false );
    ModulesViewModelTestAccess::applyPendingTo( _model, path );
    SW_EXPECT_FALSE( _model.hasPending() );
    SW_EXPECT_TRUE( _model.hasChangedSinceStart() );

    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_TRUE( text.find( "Game_Child" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "false" ) != string::npos );

    preview( "Game_Child", true ); // 기본과 같아지면 줄을 지운다
    ModulesViewModelTestAccess::applyPendingTo( _model, path );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_TRUE( text.find( "Game_Child" ) == string::npos );
}

SW_TEST_CASE_F( ModulesViewModelTest, ApplyToUnreadableManifestLeavesNoChangeMark )
{
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "ModulesPanel.ModulesProjectManifestCould" );
    preview( "Game_Child", false );
    ModulesViewModelTestAccess::applyPendingTo( _model, test::TestRunner::makeScratchPath( "Missing.module.json" ) );
    SW_EXPECT_FALSE( _model.hasPending() ); // 성공 여부와 관계없이 미리보기를 닫는다
    SW_EXPECT_FALSE( _model.hasChangedSinceStart() );
}

// 결함: 읽기에 실패해도 옛 카탈로그의 해석이 남아, 없는 모듈이 켜진 것으로 보였다.
SW_TEST_CASE_F( ModulesViewModelTest, FailedReloadDropsTheOldResolution )
{
    SW_EXPECT_LOG( "ModulesPanel.ModulesCatalogCouldNot" );
    SW_EXPECT_TRUE( _model.getResolution().isActive( "Game_Base" ) );

    _model.applyModuleTable( "not a table line\n" );

    SW_EXPECT_FALSE( _model.getLoadError().empty() );
    SW_EXPECT_FALSE( _model.getResolution().isActive( "Game_Base" ) );
    SW_EXPECT_TRUE( _model.getResolution()._listInactive.empty() );
    SW_EXPECT_EQUAL( size_t{ 0 }, ModuleCatalogTestAccess::getManifestCount( _model.getCatalog() ) );
}

// 결함: "읽었는가" 를 모듈 수로 가려, 빈 목록은 그리기마다 다시 읽었다 — 패널은 `isReady` 가 아닐 때만 요청한다.
SW_TEST_CASE( ModulesViewModelLoadTest, EmptyTableCountsAsRead )
{
    ModulesViewModel model;
    SW_EXPECT_FALSE( model.isReady() );
    model.applyModuleTable( "" );
    SW_EXPECT_TRUE( model.isReady() );
    SW_EXPECT_TRUE( model.getLoadError().empty() );
    SW_EXPECT_EQUAL( size_t{ 0 }, ModuleCatalogTestAccess::getManifestCount( model.getCatalog() ) );
}

SW_TEST_CASE( ModulesViewModelLoadTest, EveryListedTypeHasANameAndOnlyEditorAndGameAreLocked )
{
    for ( const ModuleType type : ModulesViewModel::kArrTypeOrder )
    {
        SW_EXPECT_FALSE( string_view( LocalizedText::findEnum( type ) ).empty() );
        SW_EXPECT_TRUE( ( type == ModuleType::Editor || type == ModuleType::Game ) == ModulesViewModel::isLocked( type ) );
    }
}

SW_TEST_FILE_END()
