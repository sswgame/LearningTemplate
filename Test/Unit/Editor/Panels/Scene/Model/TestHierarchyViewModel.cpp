#include "pch.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Scene/Model/HierarchyViewModel.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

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
                if ( entry._id == objectID && entry._kind == sw::editor::HierarchyRowKind::Object )
                    return &entry;
            }
            return nullptr;
        }

        /** @brief @p state 에서 @p objectID 행이 이름 칸을 열고 있으면 true 입니다. */
        static bool isRenaming( const sw::editor::HierarchyViewState& state, uint64 objectID )
        {
            for ( const sw::editor::HierarchyRowEntry& entry : state._listEntry )
            {
                if ( entry._id == objectID && entry._kind == sw::editor::HierarchyRowKind::Object )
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
SW_TEST_CASE( HierarchyViewModelTest, RenameEndsWhenItsRowIsFilteredOut, ._tags = "editorApp" )
{
    using Internal                        = HierarchyViewModelTestInternal;
    sw::GameObjectManager* const pManager = sw::editor::EditorSceneUtil::getActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    sw::GameObject* const pObject = pManager->createGameObject( sw::hashed_string( "HierarchyRenameProbe" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const uint64 objectID = pObject->getObjectID();

    sw::editor::HierarchyViewModel       viewModel;
    sw::editor::HierarchyRowVisibleRange window{};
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
SW_TEST_CASE( HierarchyViewModelTest, RowTextIsRebuiltOnlyWhenItsInputsChange, ._tags = "editorApp" )
{
    using Internal                        = HierarchyViewModelTestInternal;
    sw::GameObjectManager* const pManager = sw::editor::EditorSceneUtil::getActiveObjectManager();
    SW_REQUIRE_NOT_NULL( pManager );
    sw::GameObject* const pObject = pManager->createGameObject( sw::hashed_string( "HierarchyTextProbe" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const uint64 objectID = pObject->getObjectID();

    sw::editor::HierarchyViewModel       viewModel;
    sw::editor::HierarchyRowVisibleRange window{};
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
 * @brief [HierarchyViewModelTest] 선택한 것만 보기는 선택 밖을 숨기고, 다시 부르면 그때 숨긴 것만 되돌린다(눈을 꺼 둔 것은 꺼진 채다)
 */
SW_TEST_CASE( HierarchyViewModelTest, IsolateSelectionRestoresOnlyWhatItHid, ._tags = "editorApp" )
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
