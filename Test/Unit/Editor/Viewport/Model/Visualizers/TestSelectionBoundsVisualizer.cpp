#include "pch.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"
#include "Editor/Viewport/Model/Visualizers/SelectionBoundsVisualizer.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSelectionBoundsVisualizer )

/**
 * @brief [SelectionBoundsSweepTest] 트랜스폼 변화는 다음 갱신에 바로, 알림이 없는 숨김은 한 바퀴 뒤에 상자에 반영된다
 */
SW_TEST_CASE( SelectionBoundsSweepTest, ReflectsMovesAtOnceAndHidingWithinOneRound )
{
    SW_REQUIRE_NOT_NULL( sw::editor::findEditorScope() );
    sw::SceneSubsystem* pSceneManager = sw::editor::findSubsystem<sw::SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    sw::Scene* pScene = pSceneManager->createPreviewScene( "SelectionBoundsPreview" );
    SW_REQUIRE_NOT_NULL( pScene );
    sw::GameObjectManager& manager = *pScene->getObjectManager();

    // 한 번 갱신이 보는 수보다 많아야 바퀴가 나뉜다. 메시 없는 MeshComponent 의 월드 상자는 단위 상자다
    constexpr uint32            kCount = sw::editor::SelectionBoundsSweep::kObjectsPerUpdate + 100;
    sw::vector<sw::GameObject*> listObject;
    sw::MeshComponent*          pLastMesh = nullptr;
    for ( uint32 index = 0; index < kCount; ++index )
    {
        sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( "SweepObject" ) );
        SW_REQUIRE_NOT_NULL( pObject );
        pLastMesh = pObject->addComponent<sw::MeshComponent>();
        SW_REQUIRE_NOT_NULL( pLastMesh );
        pLastMesh->setLocalPosition( sw::float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
        listObject.push_back( pObject );
    }

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    {
        sw::editor::EditorSelectionSubsystem selection;
        selection.linkPreviewScope( *pScene, stack );
        selection.selectObjects( listObject );
        manager.flushSceneTransforms();

        sw::editor::SelectionBoundsSweep sweep;
        sweep.update( selection );
        SW_REQUIRE_EQUAL( size_t{ sw::editor::EditorVisualizerDrawList::kMaxDrawnSelectionCount }, sweep.getDrawnHandles().size() );
        SW_REQUIRE_NOT_NULL( sweep.findRestBox() );
        SW_EXPECT_EQUAL( static_cast<float32>( kCount - 1 ) + 0.5f, sweep.findRestBox()->_max._x );

        pLastMesh->setLocalPosition( sw::float3{ 1000.0f, 0.0f, 0.0f } );
        manager.flushSceneTransforms();
        sweep.update( selection );
        SW_REQUIRE_NOT_NULL( sweep.findRestBox() );
        SW_EXPECT_EQUAL( 1000.5f, sweep.findRestBox()->_max._x );

        listObject[0]->setRenderHidden( true );
        sweep.update( selection );
        SW_EXPECT_TRUE( sweep.getDrawnHandles().front() == listObject[0]->getHandle() ); // 바퀴가 끝나기 전에는 지난 결과다
        sweep.update( selection );
        SW_EXPECT_TRUE( sweep.getDrawnHandles().front() == listObject[1]->getHandle() );
    }
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

SW_TEST_FILE_END()
