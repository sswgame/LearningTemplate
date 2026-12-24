#include "pch.h"

#define SW_TEST_INTERNAL // `ScopedDeterministicRunPolicy` 가 엔진 서비스를 직접 쓴다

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
#include "Unit/Engine/Base/ScopedDeterministicRunPolicy.h"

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
    sw::GameObjectManager&                         manager = *pScene->getObjectManager();
    const sw::test::ScopedDeterministicRunPolicy   budgeted{ false }; // 나눠 도는 것을 본다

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
        // 모아 둔 상자는 오브젝트에서 바로 읽은 것과 같다
        SW_REQUIRE_EQUAL( sweep.getDrawnHandles().size(), sweep.getDrawnBoxes().size() );
        SW_EXPECT_EQUAL( 1.5f, sweep.getDrawnBoxes().front()._max._x );
        SW_EXPECT_EQUAL( 256.5f, sweep.getDrawnBoxes().back()._max._x );

        // 플레이 중의 이동은 처음부터 돌지 않고 나눠 돈다 — 감싸는 상자는 바퀴가 끝나야 따라간다
        pLastMesh->setLocalPosition( sw::float3{ 2000.0f, 0.0f, 0.0f } );
        manager.flushSceneTransforms();
        sweep.update( selection, true );
        SW_EXPECT_EQUAL( 1000.5f, sweep.findRestBox()->_max._x );
        sweep.update( selection, true );
        SW_EXPECT_EQUAL( 2000.5f, sweep.findRestBox()->_max._x );

        // 결정적 실행은 플레이 중에도 한 번에 다 돈다
        {
            const sw::test::ScopedDeterministicRunPolicy deterministic{ true };
            pLastMesh->setLocalPosition( sw::float3{ 3000.0f, 0.0f, 0.0f } );
            manager.flushSceneTransforms();
            sweep.update( selection, true );
            SW_EXPECT_EQUAL( 3000.5f, sweep.findRestBox()->_max._x );
        }

        // 플레이 중의 하나씩 그리는 상자는 바퀴를 기다리지 않는다
        sw::MeshComponent* pDrawnMesh = listObject[1]->getComponent<sw::MeshComponent>();
        SW_REQUIRE_NOT_NULL( pDrawnMesh );
        pDrawnMesh->setLocalPosition( sw::float3{ -50.0f, 0.0f, 0.0f } );
        manager.flushSceneTransforms();
        sweep.update( selection, true );
        SW_EXPECT_EQUAL( -49.5f, sweep.getDrawnBoxes().front()._max._x );
    }
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

/**
 * @brief [SelectionBoundsSweepTest] 미리보기에 묶인 선택은 핸들을 그 씬의 매니저에서 풀고, 사라진 대상은 여러 핸들 조회에서 빠진다
 */
SW_TEST_CASE( SelectionBoundsSweepTest, ResolvesHandlesInTheSelectionScene )
{
    sw::SceneSubsystem* pSceneManager = sw::editor::findSubsystem<sw::SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    sw::Scene* pScene = pSceneManager->createPreviewScene( "SelectionManagerPreview" );
    SW_REQUIRE_NOT_NULL( pScene );
    sw::GameObjectManager& manager = *pScene->getObjectManager();
    sw::GameObject*        pKept   = manager.createGameObject( sw::hashed_string( "Kept" ) );
    sw::GameObject*        pGone   = manager.createGameObject( sw::hashed_string( "Gone" ) );
    SW_REQUIRE_NOT_NULL( pKept );
    SW_REQUIRE_NOT_NULL( pGone );

    sw::CommandStack stack{
        sw::UndoBufferLimit{ 128u, 1ull << 20 }
    };
    {
        sw::editor::EditorSelectionSubsystem selection;
        selection.linkPreviewScope( *pScene, stack );
        selection.selectObjects( sw::vector<sw::GameObject*>{ pKept, pGone } );
        SW_EXPECT_TRUE( selection.findObjectManager() == &manager );

        manager.destroyGameObject( pGone );
        manager.processDeferredDestruction();
        sw::vector<sw::GameObject*> listLive;
        selection.getSelectedObjects( listLive );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listLive.size() );
        SW_EXPECT_TRUE( listLive[0] == pKept );
        SW_EXPECT_TRUE( selection.hasLiveSelectedObject() );
        selection.pruneInvalid();
        SW_EXPECT_EQUAL( size_t{ 1 }, selection.getSelectedObjectCount() );
    }
    SW_EXPECT_TRUE( pSceneManager->destroyPreviewScene( pScene ) );
}

SW_TEST_FILE_END()
