// EditorRenderedThumbnailCacheTest: 렌더 썸네일 캐시의 예약과 미리보기 씬 수명, 대상 경계 상자(GPU 없이 — 그린 그림은 시나리오 content_thumbnails 가 본다).
#include "pch.h"

#include "Core/Math/AABB.h"

#include "Editor/Common/GUI/Model/EditorRenderedThumbnailCache.h"
#include "Editor/Common/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorRenderedThumbnailCache )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorRenderedThumbnailCacheTest] 렌더할 것이 없는 종류 · 빈 경로는 예약하지 않고, 예약한 카드가 화면에서 사라지면 남은 일로 세지 않습니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, OnlyVisibleSubjectsArePending )
{
    SW_REQUIRE_NOT_NULL( editor::findEditorScope() );
    EditorRenderedThumbnailCache cache;
    cache.update( 0 );
    SW_EXPECT_TRUE( cache.findTexture( {}, EditorThumbnailSubject::Mesh ) == nullptr );
    SW_EXPECT_TRUE( cache.findTexture( "common/a.dds", EditorThumbnailSubject::None ) == nullptr );
    SW_EXPECT_FALSE( cache.hasPendingJobs() );

    SW_EXPECT_TRUE( cache.findTexture( "Cube", EditorThumbnailSubject::Mesh ) == nullptr );
    SW_EXPECT_TRUE( cache.hasPendingJobs() );
    cache.update( 0 );
    cache.update( 0 ); // 한 프레임 동안 아무도 찾지 않았다
    SW_EXPECT_FALSE( cache.hasPendingJobs() );
}

/** @brief [EditorRenderedThumbnailCacheTest] 콘텐츠 번호를 알기 전에는 씬을 만들지 않고, 그릴 것이 있는 동안만 씬 하나를 들며, 접기 · 화면에서 사라짐 · 종료가 그 씬을 놓습니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, PreviewSceneLivesOnlyWhileRendering )
{
    SW_REQUIRE_NOT_NULL( editor::findEditorScope() );
    const SceneSubsystem* pSceneManager = editor::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    const size_t                 startCount = pSceneManager->getPreviewScenes().size();
    EditorRenderedThumbnailCache cache;
    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    (void)cache.findTexture( "Sphere", EditorThumbnailSubject::Mesh );
    cache.update( 0 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );

    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    cache.update( 1 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount + 1 );
    cache.releaseScene();
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );

    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    SW_EXPECT_TRUE( cache.hasPendingJobs() ); // 그만둔 것은 예약으로 남는다
    cache.update( 1 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount + 1 );
    cache.update( 1 );
    cache.update( 1 ); // 카드가 사라졌다
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );

    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    cache.update( 1 );
    cache.clear();
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );
    SW_EXPECT_FALSE( cache.hasPendingJobs() );
}

/** @brief [EditorRenderedThumbnailCacheTest] 대상 상자는 보이는 메시를 모두 덮고, 감춘 메시와 메시를 받지 못한 컴포넌트는 세지 않습니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, SubjectBoundsCoverVisibleMeshes )
{
    GameObjectManager manager;
    AABB              bounds;
    SW_EXPECT_FALSE( EditorRenderedThumbnailCache::tryComputeSubjectBounds( manager, bounds ) );
    const auto spawnCube = [&manager]( float32 x ) -> MeshComponent*
    {
        GameObject*    pObject = manager.createGameObject( hashed_string( "Part" ) );
        MeshComponent* pMesh   = pObject != nullptr ? pObject->addComponent<MeshComponent>() : nullptr;
        if ( pMesh != nullptr )
        {
            pMesh->setMeshID( "Cube" );
            pMesh->setLocalPosition( float3{ x, 0.0f, 0.0f } );
        }
        return pMesh;
    };
    SW_REQUIRE_NOT_NULL( spawnCube( -2.0f ) );
    SW_REQUIRE_NOT_NULL( spawnCube( 4.0f ) );
    MeshComponent* pHidden = spawnCube( 50.0f );
    SW_REQUIRE_NOT_NULL( pHidden );
    pHidden->setVisible( false );
    SW_REQUIRE_TRUE( EditorRenderedThumbnailCache::tryComputeSubjectBounds( manager, bounds ) );
    SW_EXPECT_NEAR( bounds.getCenter()._x, 1.0f, 0.001f );
    SW_EXPECT_NEAR( bounds.getExtents()._x, 3.5f, 0.001f );
}

SW_TEST_FILE_END()
