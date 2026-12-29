#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Level/Scene/Model/DataLayersViewModel.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSettings.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDataLayersViewModel )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct DataLayersViewModelTestAccess @brief `DataLayersViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DataLayersViewModelTestAccess
    {
        static constexpr const utf8* kHideLayerObjects = "hideLayerObjects";
        static constexpr const utf8* kShowLayerObjects = "showLayerObjects";

        static void hideLayerObjects( DataLayersViewModel& self, const string& name, const vector<GameObject*>& listObject ) { test::ReflectedMethod<void( const string&, const vector<GameObject*>& )>::call( self, kHideLayerObjects, name, listObject ); }
        static void showLayerObjects( DataLayersViewModel& self, const string& name, GameObjectManager& manager ) { test::ReflectedMethod<void( const string&, GameObjectManager& )>::call( self, kShowLayerObjects, name, manager ); }
    };
} // namespace

// DataLayersViewModelTest — 데이터 레이어 창의 ViewModel 명령. 결함: "On at load" 칸이 씬 설정을 되돌리기 · dirty 없이 바로 고쳤다.

namespace
{
    struct DataLayersViewModelTestInternal
    {
        static constexpr const utf8* kProbeLayer = "DataLayersViewModelProbe";

        /** @brief 활성 씬 설정에서 시험 레이어의 처음 상태입니다. 레이어가 없으면 false 입니다. */
        static bool isProbeInitiallyActive( const sw::Scene& scene )
        {
            const sw::SceneDataLayerDef* pLayer = scene.getSceneSettings().findDataLayer( kProbeLayer );
            return pLayer != nullptr && pLayer->_bInitiallyActive;
        }
    };
} // namespace

/**
 * @brief [DataLayersViewModelTest] 처음 상태 명령은 되돌리기 한 단계다 — 되돌리면 꺼지고 다시 하면 켜진다. 같은 값이면 기록이 늘지 않는다
 * @details 되돌리기 단계는 활성 씬을 찾으므로 에디터의 활성 씬에 시험 레이어를 잠시 선언하고 끝에 설정 · dirty 를 돌려 둔다. 메인 스택 대신 지역 스택을 범위에 건다.
 */
SW_TEST_CASE( DataLayersViewModelTest, InitiallyActiveIsOneUndoStep, ._pTags = "editorApp" )
{
    using Internal = DataLayersViewModelTestInternal;

    sw::Scene* const pScene = sw::editor::EditorSceneUtil::getActiveScene();
    SW_REQUIRE_NOT_NULL( pScene );
    SW_REQUIRE_NOT_NULL( sw::editor::EditorSubsystem::findEditorScope() ); // 헤드리스 에디터의 서비스 범위 안에서 돈다
    sw::editor::EditorWorkspaceSubsystem& workspace = sw::editor::EditorSubsystem::getSubsystem<sw::editor::EditorWorkspaceSubsystem>();
    const bool                            bWasDirty = workspace.isSceneUnsaved();
    const sw::SceneSettings               original  = pScene->getSceneSettings();
    sw::SceneSettings                     withProbe = original;
    sw::SceneDataLayerDef                 probe{};
    probe._name             = Internal::kProbeLayer;
    probe._bInitiallyActive = false;
    withProbe._listDataLayer.push_back( probe );
    pScene->setSceneSettings( withProbe );

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    sw::SubsystemCollection scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
    {
        const sw::editor::ScopedEditorScope scopedEditor( scope );
        sw::editor::DataLayersViewModel     viewModel;

        viewModel.setLayerInitiallyActive( Internal::kProbeLayer, true );
        SW_EXPECT_TRUE( Internal::isProbeInitiallyActive( *pScene ) );
        SW_REQUIRE_EQUAL( stack.getCommandCount(), size_t{ 1 } );
        SW_EXPECT_TRUE( stack.getCommand( 0 )._label == "Set Data Layer On At Load" );
        SW_EXPECT_TRUE( workspace.isSceneUnsaved() );

        // ViewState 는 바뀐 값을 값으로 담는다
        sw::editor::DataLayersViewModel::State state;
        viewModel.gather( state );
        SW_EXPECT_TRUE( state._content == sw::editor::DataLayersContent::Layers );
        bool bProbeRowOn = false;
        for ( const sw::editor::DataLayerRow& row : state._listRow )
        {
            if ( row._name == Internal::kProbeLayer )
                bProbeRowOn = row._bInitiallyActive != SW_FALSE;
        }
        SW_EXPECT_TRUE( bProbeRowOn );

        // 이미 그 값이면 기록이 늘지 않는다
        viewModel.setLayerInitiallyActive( Internal::kProbeLayer, true );
        SW_EXPECT_EQUAL( stack.getCommandCount(), size_t{ 1 } );

        stack.undo();
        SW_EXPECT_FALSE( Internal::isProbeInitiallyActive( *pScene ) );
        stack.redo();
        SW_EXPECT_TRUE( Internal::isProbeInitiallyActive( *pScene ) );
    }
    pScene->setSceneSettings( original );
    if ( bWasDirty == false )
        workspace.markSceneSaved();
}

/**
 * @brief [DataLayersViewModelTest] 레이어를 감췄다 켜도 하이어라키 눈으로 숨긴 오브젝트는 숨은 채다. 레이어가 숨긴 오브젝트만 다시 보인다
 * @details 결함: 레이어 켜기가 레이어의 모든 오브젝트 숨김 비트를 내려 눈으로 숨긴 오브젝트가 다시 보였다(두 기능이 같은 렌더 숨김 비트를 쓴다).
 */
SW_TEST_CASE( DataLayersViewModelTest, ShowingALayerKeepsEyeHiddenObjects )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pEyeHidden = manager.createGameObject( sw::hashed_string( "EyeHidden" ) );
    sw::GameObject*       pVisible   = manager.createGameObject( sw::hashed_string( "Visible" ) );
    SW_REQUIRE_NOT_NULL( pEyeHidden );
    SW_REQUIRE_NOT_NULL( pVisible );
    sw::editor::EditorSceneCommands::setHiddenInEditor( pEyeHidden, true, sw::editor::EditorHiddenScope::WithChildren );

    sw::editor::DataLayersViewModel viewModel;
    DataLayersViewModelTestAccess::hideLayerObjects( viewModel, "Layer", { pEyeHidden, pVisible } );
    SW_EXPECT_TRUE( pEyeHidden->isRenderHidden() );
    SW_EXPECT_TRUE( pVisible->isRenderHidden() );

    DataLayersViewModelTestAccess::showLayerObjects( viewModel, "Layer", manager );
    SW_EXPECT_TRUE( pEyeHidden->isRenderHidden() );
    SW_EXPECT_FALSE( pVisible->isRenderHidden() );
}

/**
 * @brief [DataLayersViewModelTest] 두 레이어에 든 오브젝트는 어느 차례로 켜든 두 레이어를 모두 켜야 보인다
 * @details 결함: 레이어는 감출 때 보이던 오브젝트만 적어, 다른 레이어가 먼저 숨긴 오브젝트는 기록에 없었다. 먼저 감춘 레이어를 켜면 뒤 레이어가 감춘 채인데도 보였고,
 *          차례를 바꾸면 두 레이어를 다 켜도 숨은 채로 남았다.
 */
SW_TEST_CASE( DataLayersViewModelTest, ObjectOnTwoLayersShowsWhenBothAreOn )
{
    for ( const bool bShowFirstLayerFirst : { true, false } )
    {
        sw::GameObjectManager manager;
        sw::GameObject*       pShared = manager.createGameObject( sw::hashed_string( "Shared" ) );
        SW_REQUIRE_NOT_NULL( pShared );

        sw::editor::DataLayersViewModel viewModel;
        DataLayersViewModelTestAccess::hideLayerObjects( viewModel, "A", { pShared } );
        DataLayersViewModelTestAccess::hideLayerObjects( viewModel, "B", { pShared } );
        SW_EXPECT_TRUE( pShared->isRenderHidden() );

        DataLayersViewModelTestAccess::showLayerObjects( viewModel, bShowFirstLayerFirst ? "A" : "B", manager );
        SW_EXPECT_TRUE( pShared->isRenderHidden() );
        DataLayersViewModelTestAccess::showLayerObjects( viewModel, bShowFirstLayerFirst ? "B" : "A", manager );
        SW_EXPECT_FALSE( pShared->isRenderHidden() );
    }
}

SW_TEST_FILE_END()
