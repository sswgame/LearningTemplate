#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Level/Scene/Model/HierarchyViewModel.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestHierarchyViewModel )

// HierarchyViewModelTest — 계층 창 ViewModel 의 gather 상태.

namespace
{
    struct HierarchyViewModelTestInternal
    {
        /** @brief @p state 의 @p objectID 오브젝트 행입니다. 없으면 nullptr 입니다. */
        static sw::editor::HierarchyRowEntry* findObjectEntry( sw::editor::HierarchyViewState& state, uint64 objectID )
        {
            for ( sw::editor::HierarchyRowEntry& entry : state._listEntry )
            {
                if ( entry._id == objectID && entry._type == sw::editor::HierarchyRowType::Object )
                    return &entry;
            }
            return nullptr;
        }

        /** @brief @p state 에서 @p objectID 행이 이름 칸을 열고 있으면 true 입니다. */
        static bool isRenaming( const sw::editor::HierarchyViewState& state, uint64 objectID )
        {
            for ( const sw::editor::HierarchyRowEntry& entry : state._listEntry )
            {
                if ( entry._id == objectID && entry._type == sw::editor::HierarchyRowType::Object )
                    return entry._bRenaming != 0;
            }
            return false;
        }
    };
} // namespace

/**
 * @brief [HierarchyViewModelTest] 이름 바꾸는 행이 필터로 빠지면 이름 바꾸기가 끝난다 — 필터를 지운 뒤 옛 칸이 다시 열리지 않는다
 * @details 결함: 이름 칸은 행이 그려질 때만 확정 · 취소를 받는데, 행이 빠져도 상태가 남아 행이 돌아오면 옛 칸이 저절로 열렸다.
 */
SW_TEST_CASE( HierarchyViewModelTest, RenameEndsWhenItsRowIsFilteredOut, ._pTags = "editorApp" )
{
    using Internal                        = HierarchyViewModelTestInternal;
    sw::GameObjectManager* const pManager = sw::editor::EditorSceneUtil::getActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    sw::GameObject* const pObject = pManager->createGameObject( sw::hashed_string( "HierarchyRenameProbe" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const uint64 objectID = pObject->getObjectID();

    sw::editor::HierarchyViewModel       viewModel;
    sw::editor::HierarchyViewModel::RowVisibleRange window{};
    window._bSkipOffscreenRows = SW_FALSE;
    sw::editor::HierarchyViewState state;
    viewModel.requestRename( objectID );
    viewModel.gather( "", window, state );
    SW_EXPECT_TRUE( state._bRenameStarted != 0 );
    SW_EXPECT_TRUE( Internal::isRenaming( state, objectID ) );

    viewModel.gather( "HierarchyRenameProbeFilteredOut", window, state );
    viewModel.gather( "", window, state );
    SW_EXPECT_FALSE( state._bRenameStarted != 0 );
    SW_EXPECT_FALSE( Internal::isRenaming( state, objectID ) );
    pManager->destroyGameObject( pObject->getHandle() );
}

/**
 * @brief [HierarchyViewModelTest] 입력이 그대로인 행의 글은 다시 짓지 않고, 이름이 바뀌면 다음 gather 에 다시 짓는다
 */
SW_TEST_CASE( HierarchyViewModelTest, RowTextIsRebuiltOnlyWhenItsInputsChange, ._pTags = "editorApp" )
{
    using Internal                        = HierarchyViewModelTestInternal;
    sw::GameObjectManager* const pManager = sw::editor::EditorSceneUtil::getActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    sw::GameObject* const pObject = pManager->createGameObject( sw::hashed_string( "HierarchyTextProbe" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const uint64 objectID = pObject->getObjectID();

    sw::editor::HierarchyViewModel       viewModel;
    sw::editor::HierarchyViewModel::RowVisibleRange window{};
    window._bSkipOffscreenRows = SW_FALSE;
    sw::editor::HierarchyViewState state;
    viewModel.gather( "", window, state );
    sw::editor::HierarchyRowEntry* pEntry = Internal::findObjectEntry( state, objectID );
    SW_REQUIRE_NOT_NULL( pEntry );

    // 지어 둔 글에 표시를 해 둔다 — 다시 지으면 지워진다
    pEntry->_label = "cached";
    viewModel.gather( "", window, state );
    pEntry = Internal::findObjectEntry( state, objectID );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_EXPECT_TRUE( pEntry->_label == "cached" );

    pObject->setName( sw::hashed_string( "HierarchyTextRenamed" ) );
    viewModel.gather( "", window, state );
    pEntry = Internal::findObjectEntry( state, objectID );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_EXPECT_TRUE( pEntry->_label.find( "HierarchyTextRenamed" ) != sw::string::npos );
    pManager->destroyGameObject( pObject->getHandle() );
}

/**
 * @brief [HierarchyViewModelTest] 행 다시 짓기를 미룬 사이에 지워진 오브젝트는 빈 줄로 넘기고(낡은 주소를 읽지 않는다), 이름 바꾸기 요청은 찬 예산이어도 그 프레임에 새 오브젝트의 행을 짓는다
 */
SW_TEST_CASE( HierarchyViewModelTest, DeferredRebuildSkipsDestroyedRowsAndRenameForcesCurrentRows, ._pTags = "editorApp" )
{
    using Internal = HierarchyViewModelTestInternal;
    const sw::test::ScopedDeterministicRunPolicy wallClock{ false };
    sw::GlobalVariableManager&                   variables = sw::editor::EditorSubsystem::getSubsystem<sw::GlobalVariableManager>();
    sw::GlobalVariableInfo* const                pWindow   = variables.findVariable( "gv_editorRefreshWindowMilliseconds" );
    sw::GlobalVariableInfo* const                pBudget   = variables.findVariable( "gv_editorRefreshBudgetMicroseconds" );
    SW_REQUIRE_NOT_NULL( pWindow );
    SW_REQUIRE_NOT_NULL( pBudget );
    // 창은 테스트보다 길게(한 시간), 예산은 가장 작게 — 다시 짓기 한 번이 1 ns 이상을 쓰므로 천 번 안에 반드시 찬다(보통 첫 번에 찬다)
    const sw::test::ScopedGlobalVariableValue longWindow{ *pWindow, "3600000" };
    const sw::test::ScopedGlobalVariableValue smallBudget{ *pBudget, "1" };
    SW_REQUIRE_TRUE( longWindow.isApplied() );
    SW_REQUIRE_TRUE( smallBudget.isApplied() );
    constexpr uint32 kMaxRebuildsUntilSpent = 1001;

    sw::GameObjectManager* const pManager = sw::editor::EditorSceneUtil::getActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    sw::GameObject* const pProbe = pManager->createGameObject( sw::hashed_string( "HierarchyDeferProbe" ) );
    SW_REQUIRE_NOT_NULL( pProbe );
    const uint64 probeID = pProbe->getObjectID();

    sw::editor::HierarchyViewModel       viewModel;
    sw::editor::HierarchyViewModel::RowVisibleRange window{};
    window._bSkipOffscreenRows = SW_FALSE;
    sw::editor::HierarchyViewState state;
    viewModel.gather( "", window, state );
    SW_REQUIRE_NOT_NULL( Internal::findObjectEntry( state, probeID ) );

    // 예산이 찰 때까지 구조를 바꿔 가며 모은다 — 찬 뒤에 만든 오브젝트는 행에 없다
    sw::vector<sw::GameObjectHandle> listCreated;
    uint64                           lateID = 0;
    for ( uint32 attempt = 0; attempt < kMaxRebuildsUntilSpent && lateID == 0; ++attempt )
    {
        sw::GameObject* const pLate = pManager->createGameObject( sw::hashed_string( "HierarchyDeferLate" ) );
        SW_REQUIRE_NOT_NULL( pLate );
        listCreated.push_back( pLate->getHandle() );
        viewModel.gather( "", window, state );
        if ( Internal::findObjectEntry( state, pLate->getObjectID() ) == nullptr )
            lateID = pLate->getObjectID();
    }
    SW_REQUIRE_TRUE( lateID != 0 );

    // 미룬 사이에 지운 오브젝트 — 행 트리에는 남아 있지만 세부 없이 빈 줄이 된다
    const size_t entryCountBefore = state._listEntry.size();
    pManager->destroyGameObject( pProbe->getHandle() );
    viewModel.gather( "", window, state );
    SW_EXPECT_TRUE( Internal::findObjectEntry( state, probeID ) == nullptr );
    SW_EXPECT_EQUAL( state._listEntry.size(), entryCountBefore ); // 자리는 그대로 — 아래 행이 밀리지 않는다

    // 이름 바꾸기 요청은 그 행이 이번 프레임에 있어야 한다
    viewModel.requestRename( lateID );
    viewModel.gather( "", window, state );
    SW_EXPECT_TRUE( Internal::isRenaming( state, lateID ) );
    SW_EXPECT_TRUE( Internal::findObjectEntry( state, probeID ) == nullptr );
    viewModel.endRename();

    for ( const sw::GameObjectHandle handle : listCreated )
    {
        pManager->destroyGameObject( handle );
    }
}

/**
 * @brief [HierarchyViewModelTest] 선택한 것만 보기는 선택 밖을 숨기고, 다시 부르면 그때 숨긴 것만 되돌린다(눈을 꺼 둔 것은 꺼진 채다)
 */
SW_TEST_CASE( HierarchyViewModelTest, IsolateSelectionRestoresOnlyWhatItHid, ._pTags = "editorApp" )
{
    sw::GameObjectManager* const pManager = sw::editor::EditorSceneUtil::getActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    sw::GameObject* const pKept   = pManager->createGameObject( sw::hashed_string( "IsolateKept" ) );
    sw::GameObject* const pOther  = pManager->createGameObject( sw::hashed_string( "IsolateOther" ) );
    sw::GameObject* const pHidden = pManager->createGameObject( sw::hashed_string( "IsolateAlreadyHidden" ) );
    SW_REQUIRE_NOT_NULL( pKept );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_REQUIRE_NOT_NULL( pHidden );

    sw::editor::HierarchyViewModel viewModel;
    viewModel.setHiddenInEditor( pHidden->getObjectID(), true );
    viewModel.clickRow( pKept->getObjectID(), sw::SelectionMode::Replace );
    viewModel.toggleIsolateSelection();
    SW_EXPECT_FALSE( pKept->isRenderHidden() );
    SW_EXPECT_TRUE( pOther->isRenderHidden() );
    viewModel.toggleIsolateSelection();
    SW_EXPECT_FALSE( pOther->isRenderHidden() );
    SW_EXPECT_TRUE( pHidden->isRenderHidden() );

    pManager->destroyGameObject( pKept->getHandle() );
    pManager->destroyGameObject( pOther->getHandle() );
    pManager->destroyGameObject( pHidden->getHandle() );
}

SW_TEST_FILE_END()
