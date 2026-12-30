#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Panels/Config/GlobalVariables/Model/GlobalVariablesViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Core/GlobalVariable/GlobalVariableManagerTestAccess.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGlobalVariablesViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct GlobalVariablesViewModelTestAccess @brief `GlobalVariablesViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GlobalVariablesViewModelTestAccess
    {
        static constexpr const utf8* kRefreshVariableListFrom = "refreshVariableListFrom";

        static constexpr const utf8* kPollPresetFilesIn = "pollPresetFilesIn";
        static constexpr const utf8* kMarkPresetListStale = "markPresetListStale";

        static const vector<GlobalVariableInfo*>& refreshVariableList( GlobalVariablesViewModel& self, const GlobalVariableManager& gvm, string_view filterText ) { return test::ReflectedMethod<const vector<GlobalVariableInfo*>&( const GlobalVariableManager&, string_view )>::call( self, kRefreshVariableListFrom, gvm, filterText ); }
        static bool                               pollPresetFilesIn( GlobalVariablesViewModel& self, const DiskPath& presetFolder ) { return test::ReflectedMethod<bool( const DiskPath& )>::call( self, kPollPresetFilesIn, presetFolder ); }
        static void                               markPresetListStale( GlobalVariablesViewModel& self ) { test::ReflectedMethod<void()>::call( self, kMarkPresetListStale ); }
    };

    /** @brief 기록이 읽을 위젯 상호작용입니다. 패널의 `EditorWidgets::getEditInteraction` 자리를 테스트가 @p interaction 으로 정한다. */
    UndoRecorder::InteractionDelegate readInteraction( const EditInteraction& interaction )
    {
        return SW_DELEGATE_LAMBDA( UndoRecorder::InteractionDelegate, [&interaction]()
        { return interaction; } );
    }

    /** @brief 자기만의 매니저에 변수 넷(테스트용 하나 포함)을 둡니다 — 모듈 · 이름 순은 gv_beta, gv_zeta(ModA), gv_alpha(ModB)입니다. */
    struct GlobalVariablesViewModelTest
    {
        GlobalVariableManager       _manager;
        CommandStack                _stack;
        EditInteraction             _interaction;
        EditSnapshotHistory<string> _history;
        GlobalVariablesViewModel    _model;
        GlobalValue<int32>          _value;

        GlobalVariablesViewModelTest()
            : _manager{}
            , _stack{ test::EditorTestWorkspace::makeUndoLimit() }
            , _interaction{ EditInteraction::Commit }
            , _history{ _stack }
            , _model{ _history }
            , _value{ 0 }
        {
            _history.bindBaseline( readInteraction( _interaction ) );
            SW_EXPECT_TRUE( GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_zeta", _value, int32{ 0 }, "last letter", "", "ModA" ) );
            SW_EXPECT_TRUE( GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_alpha", _value, int32{ 0 }, "first letter", "", "ModB" ) );
            SW_EXPECT_TRUE( GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_beta", _value, int32{ 0 }, "second letter", "", "ModA" ) );
            SW_EXPECT_TRUE( GlobalVariableManagerTestAccess::registerVariable( _manager, "gv_testOnly", _value, int32{ 0 }, "switch", "", "ModA", true ) );
        }

        /** @brief 훑기가 끝날 때까지 폴링합니다(작업 시스템이 있으면 워커가 돈다). 시한 안에 끝나면 true 입니다. */
        bool waitForPresetScan( const AbsolutePath& folder )
        {
            return test::TestRunner::waitUntil( [this, folder]()
            { return GlobalVariablesViewModelTestAccess::pollPresetFilesIn( _model, folder ) == false; } );
        }
    };
} // namespace

SW_TEST_CASE_F( GlobalVariablesViewModelTest, ListSortsByModuleThenNameAndHidesTestOnly )
{
    const vector<GlobalVariableInfo*>& listVisible = GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "" );

    SW_REQUIRE_EQUAL( size_t{ 3 }, listVisible.size() );
    SW_EXPECT_TRUE( listVisible[0]->_name == "gv_beta" );
    SW_EXPECT_TRUE( listVisible[1]->_name == "gv_zeta" );
    SW_EXPECT_TRUE( listVisible[2]->_name == "gv_alpha" );
    SW_EXPECT_EQUAL( 3u, _model.getTotalVariableCount() );
}

SW_TEST_CASE_F( GlobalVariablesViewModelTest, FilterMatchesNameDescriptionAndModule )
{
    SW_EXPECT_EQUAL( size_t{ 1 }, GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "ALPHA" ).size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "last letter" ).size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "moda" ).size() );
    SW_EXPECT_TRUE( GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "gv_testOnly" ).empty() );
    SW_EXPECT_TRUE( GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "no such variable" ).empty() );
    SW_EXPECT_EQUAL( 3u, _model.getTotalVariableCount() ); // 수는 필터 전이다
}

SW_TEST_CASE_F( GlobalVariablesViewModelTest, ListRebuildsOnlyWhenFilterOrRegistrationChanges )
{
    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "gv" );
    SW_EXPECT_EQUAL( 1u, _model.getListRebuildCount() );
    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "gv" );
    SW_EXPECT_EQUAL( 1u, _model.getListRebuildCount() );

    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "gv_" );
    SW_EXPECT_EQUAL( 2u, _model.getListRebuildCount() );

    _manager.unregisterVariablesByModule( "ModB" );
    SW_EXPECT_EQUAL( size_t{ 2 }, GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "gv_" ).size() );
    SW_EXPECT_EQUAL( 3u, _model.getListRebuildCount() );
    SW_EXPECT_EQUAL( 2u, _model.getTotalVariableCount() );
}

SW_TEST_CASE_F( GlobalVariablesViewModelTest, ModuleRangesCoverTheFilteredList )
{
    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "" );
    const vector<GlobalVariablesViewModel::VariableModuleRange>& listRange = _model.getModuleRanges();
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRange.size() );
    SW_EXPECT_TRUE( listRange[0]._name == "ModA" && listRange[0]._begin == 0 && listRange[0]._end == 2 );
    SW_EXPECT_TRUE( listRange[1]._name == "ModB" && listRange[1]._begin == 2 && listRange[1]._end == 3 );

    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "alpha" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRange.size() );
    SW_EXPECT_TRUE( listRange[0]._name == "ModB" && listRange[0]._begin == 0 && listRange[0]._end == 1 );
}

SW_TEST_CASE_F( GlobalVariablesViewModelTest, PinToggleAppliesOnNextRefreshOnly )
{
    _model.requestTogglePin( "gv_beta" );
    SW_EXPECT_FALSE( _model.isPinned( "gv_beta" ) ); // 핀 섹션을 도는 중일 수 있어 미룬다

    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "" );
    SW_EXPECT_TRUE( _model.isPinned( "gv_beta" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, _model.getPinnedVariables().size() );

    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "" ); // 요청은 한 번만 적용한다
    SW_EXPECT_TRUE( _model.isPinned( "gv_beta" ) );

    _model.requestTogglePin( "gv_beta" );
    (void)GlobalVariablesViewModelTestAccess::refreshVariableList( _model, _manager, "" );
    SW_EXPECT_FALSE( _model.isPinned( "gv_beta" ) );
}

SW_TEST_CASE( GlobalVariablesViewModelPresetTest, DisplayNameDropsFolderAndSuffix )
{
    SW_EXPECT_TRUE( GlobalVariablesViewModel::makePresetDisplayName( "D:/Presets/fast.gvpreset.xml" ) == "fast" );
    SW_EXPECT_TRUE( GlobalVariablesViewModel::makePresetDisplayName( "FAST.GVPRESET.XML" ) == "FAST" );
    SW_EXPECT_TRUE( GlobalVariablesViewModel::makePresetDisplayName( "D:/other.xml" ) == "other.xml" );
}

SW_TEST_CASE( GlobalVariablesViewModelPresetTest, EmptyNameIsNotSaved )
{
    CommandStack                stack{ test::EditorTestWorkspace::makeUndoLimit() };
    const EditInteraction       interaction = EditInteraction::Commit;
    EditSnapshotHistory<string> history{ stack };
    history.bindBaseline( readInteraction( interaction ) );
    GlobalVariablesViewModel model{ history };
    SW_EXPECT_FALSE( model.savePreset( "" ) );
}

// 결함: 이름을 그대로 경로에 이어 "../x" 가 프리셋 폴더 밖에 썼다.
SW_TEST_CASE( GlobalVariablesViewModelPresetTest, NameWithPathCharacterIsRejected )
{
    SW_EXPECT_LOG( "GlobalVariablesPanel.PresetNameHasPathCharacter" );
    CommandStack                stack{ test::EditorTestWorkspace::makeUndoLimit() };
    const EditInteraction       interaction = EditInteraction::Commit;
    EditSnapshotHistory<string> history{ stack };
    history.bindBaseline( readInteraction( interaction ) );
    GlobalVariablesViewModel model{ history };
    SW_EXPECT_FALSE( model.savePreset( "../outside" ) );
    SW_EXPECT_FALSE( model.savePreset( "sub\\inside" ) );
    SW_EXPECT_FALSE( model.savePreset( "C:rooted" ) );
    SW_EXPECT_FALSE( model.savePreset( ".." ) ); // 파일 이름 판정(`PathUtil::isPlainFileName`)은 컴포넌트 프리셋과 같다
}

SW_TEST_CASE_F( GlobalVariablesViewModelTest, ScanListsOnlyPresetFiles )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "presets" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "a.gvpreset.xml" ), "<GlobalVariablesPreset/>" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "b.xml" ), "<Other/>" ).has_value() );

    SW_REQUIRE_TRUE( waitForPresetScan( folder ) );

    SW_REQUIRE_EQUAL( size_t{ 1 }, _model.getPresetFiles().size() );
    SW_EXPECT_TRUE( GlobalVariablesViewModel::makePresetDisplayName( _model.getPresetFiles()[0].str() ) == "a" );
}

SW_TEST_CASE_F( GlobalVariablesViewModelTest, CleanListIsNotScannedAgain )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "presets" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( waitForPresetScan( folder ) );
    SW_EXPECT_TRUE( _model.getPresetFiles().empty() );

    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "late.gvpreset.xml" ), "<GlobalVariablesPreset/>" ).has_value() );
    SW_EXPECT_FALSE( GlobalVariablesViewModelTestAccess::pollPresetFilesIn( _model, folder ) );
    SW_EXPECT_TRUE( _model.getPresetFiles().empty() );

    GlobalVariablesViewModelTestAccess::markPresetListStale( _model );
    SW_REQUIRE_TRUE( waitForPresetScan( folder ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, _model.getPresetFiles().size() );
}

// 결함: 훑기의 결과를 받을 때 다시 훑을 깃발을 내려, 훑는 사이에 저장한 프리셋이 다음 저장까지 목록에 없었다.
SW_TEST_CASE_F( GlobalVariablesViewModelTest, PresetSavedDuringScanIsListed )
{
    const AbsolutePath folder = test::TestRunner::makeScratchPath( "presets" );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "first.gvpreset.xml" ), "<GlobalVariablesPreset/>" ).has_value() );

    SW_EXPECT_TRUE( GlobalVariablesViewModelTestAccess::pollPresetFilesIn( _model, folder ) ); // 훑기를 건다 — 결과는 아직 받지 않았다
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "second.gvpreset.xml" ), "<GlobalVariablesPreset/>" ).has_value() );
    GlobalVariablesViewModelTestAccess::markPresetListStale( _model ); // `savePreset` 이 쓴 뒤 하는 일

    SW_REQUIRE_TRUE( waitForPresetScan( folder ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, _model.getPresetFiles().size() );
}

/**
 * @brief [GlobalVariablesViewModelUndoTest] 값 끌기 · 프리셋 불러오기 · Reset All 이 저마다 한 단계로 되돌아가고, 단계는 자기 변수만 움직인다
 */
SW_TEST_CASE( GlobalVariablesViewModelUndoTest, EditsPresetAndResetAllUndoAsOneStepEach )
{
    CommandStack                stack{ test::EditorTestWorkspace::makeUndoLimit() };
    EditInteraction             interaction = EditInteraction::Commit;
    EditSnapshotHistory<string> history{ stack };
    history.bindBaseline( readInteraction( interaction ) );
    GlobalVariablesViewModel model{ history };
    GlobalVariableInfo*      pCulling = GlobalVariablesViewModel::findVariable( "gv_shadowCascadeCulling" );
    GlobalVariableInfo*      pOther   = GlobalVariablesViewModel::findVariable( "gv_motionBlur" );
    SW_REQUIRE_TRUE( pCulling != nullptr && pOther != nullptr );
    const bool bCulling = pCulling->getValue<bool>();
    const bool bOther   = pOther->getValue<bool>();

    model.beginEdit( pCulling->_name );
    pCulling->setValue<bool>( bCulling == false );
    interaction = EditInteraction::Continuous; // 값 칸을 끄는 중이다
    model.recordEdited();
    model.flushEdit();
    SW_EXPECT_FALSE( history.getStack().undo() ); // 끄는 동안은 거절한다
    interaction = EditInteraction::Commit;                                                  // 놓았다
    model.flushEdit();
    pOther->setValue<bool>( bOther == false ); // 창 밖(콘솔)에서 고쳤다
    SW_EXPECT_TRUE( history.getStack().undo() );
    SW_EXPECT_TRUE( pCulling->getValue<bool>() == bCulling );
    SW_EXPECT_TRUE( pOther->getValue<bool>() != bOther );
    SW_EXPECT_TRUE( model.takeUndoMoved() );
    SW_EXPECT_FALSE( model.takeUndoMoved() );

    const AbsolutePath presetPath = test::TestRunner::makeScratchPath( "undo.gvpreset.xml" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( presetPath, bCulling ? R"(<GlobalVariablesPreset><Var name="gv_shadowCascadeCulling" value="false"/></GlobalVariablesPreset>)"
                                                               : R"(<GlobalVariablesPreset><Var name="gv_shadowCascadeCulling" value="true"/></GlobalVariablesPreset>)" )
                         .has_value() );
    SW_REQUIRE_TRUE( model.loadPreset( presetPath ) );
    SW_EXPECT_TRUE( pCulling->getValue<bool>() != bCulling );

    model.resetAllToDefault();
    SW_EXPECT_TRUE( pCulling->isAtDefault() );
    SW_EXPECT_TRUE( pOther->isAtDefault() );
    SW_EXPECT_TRUE( history.getStack().undo() ); // Reset All
    SW_EXPECT_TRUE( pCulling->getValue<bool>() != bCulling );
    SW_EXPECT_TRUE( pOther->getValue<bool>() != bOther );
    SW_EXPECT_TRUE( history.getStack().undo() ); // 프리셋
    SW_EXPECT_TRUE( pCulling->getValue<bool>() == bCulling );

    pOther->setValue<bool>( bOther );
}

/**
 * @brief [GlobalVariablesViewModelTest] 창은 관리자에 닿지 않고 ViewModel 이 에디터 범위의 관리자에서 변수를 찾는다(관리자 접근자는 비공개 — View 누수 단계 ①)
 */
SW_TEST_CASE( GlobalVariablesViewModelScopeTest, FindsVariablesThroughTheEditorScope )
{
    SW_EXPECT_TRUE( GlobalVariablesViewModel::findVariable( "gv_editorPanelTimes" ) != nullptr );
    SW_EXPECT_TRUE( GlobalVariablesViewModel::findVariable( "gv_noSuchVariableForTheScopeTest" ) == nullptr );
}

SW_TEST_FILE_END()
