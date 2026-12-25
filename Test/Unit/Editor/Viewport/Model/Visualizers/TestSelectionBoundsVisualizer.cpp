#include "pch.h"

#define SW_TEST_INTERNAL // `ScopedDeterministicRunPolicy` 가 엔진 서비스를 직접 쓴다

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"
#include "Editor/Viewport/Model/Visualizers/SelectionBoundsVisualizer.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Common/Workspace/EditorTestWorkspace.h"
#include "Unit/Engine/Base/ScopedDeterministicRunPolicy.h"

SW_TEST_FILE_BEGIN( TestSelectionBoundsVisualizer )

/**
 * @brief [SelectionBoundsSweepTest] 트랜스폼 변화는 다음 갱신에 바로, 알림이 없는 숨김은 한 바퀴 뒤에 상자에 반영된다
 */
SW_TEST_CASE( SelectionBoundsSweepTest, ReflectsMovesAtOnceAndHidingWithinOneRound )
{
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "SelectionBoundsPreview", []( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem& selection, sw::CommandStack& )
    {
        const sw::test::ScopedDeterministicRunPolicy   budgeted{ false }; // 나눠 도는 것을 본다

        // 한 번 갱신이 보는 수보다 많아야 바퀴가 나뉜다. 메시 없는 MeshComponent 의 월드 상자는 단위 상자다
        constexpr uint32            kCount = sw::editor::SelectionBoundsCollector::kObjectsPerUpdate + 100;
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

        selection.selectObjects( listObject );
        manager.flushSceneTransforms();

        sw::editor::SelectionBoundsCollector sweep;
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
    } );
}

/**
 * @brief [SelectionBoundsSweepTest] 선택에 들지 않은 오브젝트(씬 뷰 카메라)가 스스로 쓴 트랜스폼은 처음부터 다시 돌게 하지 않는다 — 큰 선택을 둔 채 카메라를 날려도 프레임의 일이 선택 수에 비례하지 않는다
 * @details 처음부터 다시 돌면 한 갱신에 전부 봐서 알림 없는 숨김이 그 갱신에 반영된다. 나눠 돌면 바퀴가 끝나야 반영된다 — 그 차이로 가른다. 기즈모의 대상 모으기가 보는 열쇠(`makeSceneDigest`)도 같다.
 */
SW_TEST_CASE( SelectionBoundsSweepTest, ExcludedCameraWritesDoNotRestartTheSweep )
{
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "SelectionCameraPreview", []( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem& selection, sw::CommandStack& )
    {
        const sw::test::ScopedDeterministicRunPolicy budgeted{ false }; // 나눠 도는 것을 본다

        constexpr uint32            kCount = sw::editor::SelectionBoundsCollector::kObjectsPerUpdate + 100;
        sw::vector<sw::GameObject*> listObject;
        for ( uint32 index = 0; index < kCount; ++index )
        {
            sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( "SweepObject" ) );
            SW_REQUIRE_NOT_NULL( pObject );
            sw::MeshComponent* pMesh = pObject->addComponent<sw::MeshComponent>();
            SW_REQUIRE_NOT_NULL( pMesh );
            pMesh->setLocalPosition( sw::float3{ static_cast<float32>( index ), 0.0f, 0.0f } );
            listObject.push_back( pObject );
        }
        // 선택하지 않는 오브젝트 — 씬 뷰를 그리는 카메라 자리다
        sw::GameObject* pCameraObject = manager.createGameObject( sw::hashed_string( "ViewCamera" ) );
        SW_REQUIRE_NOT_NULL( pCameraObject );
        sw::MeshComponent* pCameraPose = pCameraObject->addComponent<sw::MeshComponent>();
        SW_REQUIRE_NOT_NULL( pCameraPose );

        selection.selectObjects( listObject );
        manager.flushSceneTransforms();
        sw::editor::SelectionBoundsCollector sweep;
        sweep.update( selection );
        SW_REQUIRE_TRUE( sweep.getDrawnHandles().front() == listObject[0]->getHandle() );
        const uint64 digest = selection.makeSceneDigest();

        // 카메라만 움직인 프레임 — 쓴 쪽이 그 몫을 선택에 알린다
        listObject[0]->setRenderHidden( true );
        const uint64 generationBefore = manager.getTransformHierarchy().getGeneration();
        pCameraPose->setLocalPosition( sw::float3{ 0.0f, 50.0f, 0.0f } );
        SW_REQUIRE_TRUE( manager.getTransformHierarchy().getGeneration() != generationBefore );
        selection.excludeTransformWrites( manager.getTransformHierarchy().getGeneration() - generationBefore );
        manager.flushSceneTransforms();
        SW_EXPECT_EQUAL( digest, selection.makeSceneDigest() );
        sweep.update( selection );
        SW_EXPECT_TRUE( sweep.getDrawnHandles().front() == listObject[0]->getHandle() ); // 바퀴가 끝나지 않았다 — 처음부터 다시 돌지 않았다

        // 알리지 않은 쓰기(선택한 오브젝트의 이동)는 그 갱신에 처음부터 다시 돈다
        sw::MeshComponent* pMovedMesh = listObject[1]->getComponent<sw::MeshComponent>();
        SW_REQUIRE_NOT_NULL( pMovedMesh );
        pMovedMesh->setLocalPosition( sw::float3{ -50.0f, 0.0f, 0.0f } );
        manager.flushSceneTransforms();
        SW_EXPECT_NOT_EQUAL( digest, selection.makeSceneDigest() );
        sweep.update( selection );
        SW_EXPECT_TRUE( sweep.getDrawnHandles().front() == listObject[1]->getHandle() );
    } );
}

/**
 * @brief [SelectionBoundsSweepTest] 미리보기에 묶인 선택은 핸들을 그 씬의 매니저에서 풀고, 사라진 대상은 여러 핸들 조회에서 빠진다
 */
SW_TEST_CASE( SelectionBoundsSweepTest, ResolvesHandlesInTheSelectionScene )
{
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "SelectionManagerPreview", []( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem& selection, sw::CommandStack& )
    {
        sw::GameObject*        pKept   = manager.createGameObject( sw::hashed_string( "Kept" ) );
        sw::GameObject*        pGone   = manager.createGameObject( sw::hashed_string( "Gone" ) );
        SW_REQUIRE_NOT_NULL( pKept );
        SW_REQUIRE_NOT_NULL( pGone );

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
    } );
}

SW_TEST_FILE_END()
