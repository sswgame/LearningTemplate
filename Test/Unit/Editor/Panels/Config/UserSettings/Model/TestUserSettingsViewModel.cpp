// UserSettingsViewModelTest — 사용자 설정 창 ViewModel 의 명령(보류 · 적용 · 되돌리기)과 실패 상태 줄. 테스트 범위에 빌려 건 설정 매니저만 쓴다(사용자 파일 경로가 없어 저장하지 않는다).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Panels/Config/UserSettings/Model/UserSettingsViewModel.h"

#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Gameplay/UserSettings/UserSettingsSubsystemTestAccess.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"

SW_TEST_FILE_BEGIN( TestUserSettingsViewModel )

namespace
{
    struct UserSettingsViewModelTestInternal
    {
        static constexpr const char* kSchemaXML = "<UserSettingsSchema owner=\"engine\" version=\"1\"><Category id=\"test\"/>"
                                                  "<Setting id=\"test.flag\" category=\"test\" type=\"Bool\" default=\"true\"/>"
                                                  "<Setting id=\"test.mode\" category=\"test\" type=\"Enum\" default=\"low\"><Option value=\"low\"/><Option value=\"high\"/></Setting>"
                                                  "</UserSettingsSchema>";

        /** @brief @p state 에서 설정 @p id 의 줄입니다. 없으면 nullptr 입니다. */
        static const sw::editor::UserSettingsRow* findRow( const sw::editor::UserSettingsViewState& state, const sw::hashed_string& id )
        {
            for ( const sw::editor::UserSettingsViewState::CategoryRow& category : state._listCategory )
            {
                for ( const sw::editor::UserSettingsRow& row : category._listRow )
                {
                    if ( row._id == id )
                        return &row;
                }
            }
            return nullptr;
        }
    };
} // namespace

/** @brief [UserSettingsViewModelTest] 보류 명령은 매니저에 보류 값을 넣고 ViewState 가 보류 표시를 보인다. 적용하면 확정 값이 되고 보류가 사라진다 */
SW_TEST_CASE( UserSettingsViewModelTest, PendingThenApplyCommits )
{
    using Internal = UserSettingsViewModelTestInternal;
    sw::UserSettingsSubsystem manager;
    SW_REQUIRE_TRUE( sw::UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, Internal::kSchemaXML, "test" ) );
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &manager ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    sw::editor::UserSettingsViewModel viewModel;
    sw::editor::UserSettingsViewState state;
    const sw::hashed_string           flagID( "test.flag" );
    viewModel.gather( state );
    SW_REQUIRE_EQUAL( state._listCategory.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( state._listCategory[0]._label == "test" ); // 현지화 키가 없으면 id 다
    SW_EXPECT_FALSE( state._bPending );

    viewModel.setPendingBool( flagID, false );
    SW_EXPECT_TRUE( manager.isPending( flagID ) );
    viewModel.gather( state );
    const sw::editor::UserSettingsRow* pRow = Internal::findRow( state, flagID );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_TRUE( pRow->_bTypedValue );
    SW_EXPECT_FALSE( pRow->_bBoolValue );
    SW_EXPECT_TRUE( pRow->_bPending );
    SW_EXPECT_TRUE( state._bPending );
    SW_EXPECT_TRUE( state._status.empty() );

    viewModel.applyPending();
    SW_EXPECT_FALSE( manager.hasPendingChanges() );
    SW_EXPECT_TRUE( manager.getAppliedValue( flagID ) == "false" );
    viewModel.gather( state );
    SW_EXPECT_FALSE( state._bPending );
    SW_EXPECT_TRUE( state._status.empty() );
}

/** @brief [UserSettingsViewModelTest] 되돌리기는 보류 값을 버려 확정 값이 다시 보인다 */
SW_TEST_CASE( UserSettingsViewModelTest, RevertDropsPending )
{
    using Internal = UserSettingsViewModelTestInternal;
    sw::UserSettingsSubsystem manager;
    SW_REQUIRE_TRUE( sw::UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, Internal::kSchemaXML, "test" ) );
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &manager ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    sw::editor::UserSettingsViewModel viewModel;
    sw::editor::UserSettingsViewState state;
    const sw::hashed_string           modeID( "test.mode" );
    viewModel.setPendingText( modeID, "high" );
    viewModel.gather( state );
    const sw::editor::UserSettingsRow* pRow = Internal::findRow( state, modeID );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_TRUE( pRow->_value == "high" );
    SW_EXPECT_TRUE( pRow->_valueLabel == "high" );
    sw::vector<sw::editor::UserSettingsChoiceRow> listChoice;
    viewModel.collectChoices( modeID, listChoice );
    SW_REQUIRE_EQUAL( listChoice.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( listChoice[1]._value == "high" );

    viewModel.revertPending();
    SW_EXPECT_FALSE( manager.hasPendingChanges() );
    SW_EXPECT_TRUE( manager.getValue( modeID ) == "low" );
    viewModel.gather( state );
    pRow = Internal::findRow( state, modeID );
    SW_REQUIRE_NOT_NULL( pRow );
    SW_EXPECT_TRUE( pRow->_value == "low" );
    SW_EXPECT_FALSE( pRow->_bPending );
}

/** @brief [UserSettingsViewModelTest] 결함: 창이 보류 결과를 버려 선택지에 없는 값이 조용히 무시됐다. 거절은 상태 줄에 남고 다음에 받은 보류가 지운다 */
SW_TEST_CASE( UserSettingsViewModelTest, RejectedValueShowsStatus )
{
    using Internal = UserSettingsViewModelTestInternal;
    sw::UserSettingsSubsystem manager;
    SW_REQUIRE_TRUE( sw::UserSettingsSubsystemTestAccess::loadSchemaFromDetachedText( manager, Internal::kSchemaXML, "test" ) );
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &manager ) );
    const sw::editor::ScopedEditorScope scopedEditor( scope );

    sw::editor::UserSettingsViewModel viewModel;
    sw::editor::UserSettingsViewState state;
    const sw::hashed_string           modeID( "test.mode" );
    viewModel.setPendingText( modeID, "ultra" );
    SW_EXPECT_FALSE( manager.isPending( modeID ) );
    viewModel.gather( state );
    SW_EXPECT_FALSE( state._status.empty() );

    viewModel.setPendingText( modeID, "high" );
    viewModel.gather( state );
    SW_EXPECT_TRUE( state._status.empty() );
    SW_EXPECT_TRUE( manager.isPending( modeID ) );
}

SW_TEST_FILE_END()
