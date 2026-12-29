// EditorRenderedThumbnailCacheTest: 렌더 썸네일 캐시의 예약 · 차례 · 시한과 미리보기 씬 수명, 모듈 리로드, 원본 다이제스트(GPU 없이 — 그린 그림은 시나리오 content_thumbnails 가 본다).
#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Workspace/Asset/IEditorAssetTypeActions.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Model/EditorRenderedThumbnailCache.h"

#include "Engine/Rendering/Renderer/Capture/CaptureReadiness.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/System/Module/ModuleAutoRegisterHeads.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/EditorAssetIndexTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestEditorRenderedThumbnailCache )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorRenderedThumbnailCacheTestInternal
    {
        /** @brief 색인 없이 캐시를 한 프레임 돌립니다. */
        static void update( EditorRenderedThumbnailCache& cache, uint64 sourceRevision, MonotonicNanoseconds now = {} )
        {
            const EditorAssetIndex index;
            cache.update( sourceRevision, index, now );
        }

        /** @brief 메시가 없는 프리팹을 @p domain 에 쓰고 그 에셋 id 를 돌려줍니다. */
        static string writeEmptyPrefab( const test::ScopedScratchDomain& domain )
        {
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "empty.prefab.xml" ),
                                                 "<Prefab formatVersion=\"0\" name=\"Empty\"><GameObject _schemaVersion=\"0\" _name=\"Empty\" _bActive=\"true\"/></Prefab>" )
                                .has_value() );
            return test::ScopedScratchDomain::makeID( "empty.prefab.xml" ).str();
        }

        /** @brief 마지막에 만든 미리보기 씬에 놓인 대상의 메시 id 입니다(바닥 없는 스튜디오라 메시는 대상 하나다). 없으면 비어 있습니다. */
        static string findSubjectMeshID( const SceneSubsystem& sceneManager )
        {
            if ( sceneManager.getPreviewScenes().empty() )
                return {};
            for ( const MeshComponent* pMesh : sceneManager.getPreviewScenes().back()._scene->getObjectManager()->getPrimitiveRegistry().getAll() )
            {
                if ( pMesh != nullptr && pMesh->isPendingDestroy() == false )
                    return pMesh->getMeshID();
            }
            return {};
        }
    };
} // namespace

/** @brief [EditorRenderedThumbnailCacheTest] 렌더할 것이 없는 종류 · 빈 경로는 예약하지 않고, 예약한 카드가 화면에서 사라지면 남은 일로 세지 않습니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, OnlyVisibleSubjectsArePending )
{
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    using Internal = EditorRenderedThumbnailCacheTestInternal;
    EditorRenderedThumbnailCache cache;
    Internal::update( cache, 0 );
    SW_EXPECT_TRUE( cache.findTexture( {}, EditorThumbnailSubject::Mesh ) == nullptr );
    SW_EXPECT_TRUE( cache.findTexture( "common/a.dds", EditorThumbnailSubject::None ) == nullptr );
    SW_EXPECT_FALSE( cache.hasPendingJobs() );

    SW_EXPECT_TRUE( cache.findTexture( "Cube", EditorThumbnailSubject::Mesh ) == nullptr );
    SW_EXPECT_TRUE( cache.hasPendingJobs() );
    Internal::update( cache, 0 );
    Internal::update( cache, 0 ); // 한 프레임 동안 아무도 찾지 않았다
    SW_EXPECT_FALSE( cache.hasPendingJobs() );
}

/** @brief [EditorRenderedThumbnailCacheTest] 콘텐츠 번호를 알기 전에는 씬을 만들지 않고, 그릴 것이 있는 동안만 씬 하나를 들며, 접기 · 화면에서 사라짐 · 종료가 그 씬을 놓습니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, PreviewSceneLivesOnlyWhileRendering )
{
    using Internal = EditorRenderedThumbnailCacheTestInternal;
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    const SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    const size_t                 startCount = pSceneManager->getPreviewScenes().size();
    EditorRenderedThumbnailCache cache;
    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    (void)cache.findTexture( "Sphere", EditorThumbnailSubject::Mesh );
    Internal::update( cache, 0 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );

    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    Internal::update( cache, 1 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount + 1 );
    cache.releaseScene();
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );

    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    SW_EXPECT_TRUE( cache.hasPendingJobs() ); // 그만둔 것은 예약으로 남는다
    Internal::update( cache, 1 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount + 1 );
    Internal::update( cache, 1 );
    Internal::update( cache, 1 ); // 카드가 사라졌다
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );

    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    Internal::update( cache, 1 );
    cache.clear();
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );
    SW_EXPECT_FALSE( cache.hasPendingJobs() );
}

/** @brief [EditorRenderedThumbnailCacheTest] 끝나지 않는 카드는 시한이 지나면 비켜 다음 카드가 시작되고, 비킨 카드는 예약으로 남아 돌아가며 다시 해 봅니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, StuckCardYieldsAfterTheDeadline )
{
    using Internal = EditorRenderedThumbnailCacheTestInternal;
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    const SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    EditorRenderedThumbnailCache cache;
    MonotonicNanoseconds         now{};
    // 단위 테스트에는 렌더 타깃이 없어 어느 카드도 다 그려지지 않는다.
    const auto runFrame = [&cache, &now]( Duration elapsed )
    {
        (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
        (void)cache.findTexture( "Sphere", EditorThumbnailSubject::Mesh );
        now += elapsed;
        Internal::update( cache, 1, now );
    };
    runFrame( Duration{} );
    SW_EXPECT_EQUAL( Internal::findSubjectMeshID( *pSceneManager ), string( "Cube" ) );
    runFrame( CaptureReadiness::kReadyWait - Duration::fromSeconds( 1 ) );
    SW_EXPECT_EQUAL( Internal::findSubjectMeshID( *pSceneManager ), string( "Cube" ) );
    runFrame( Duration::fromSeconds( 1 ) ); // 시한이 찼다
    runFrame( Duration{} );
    SW_EXPECT_EQUAL( Internal::findSubjectMeshID( *pSceneManager ), string( "Sphere" ) );
    runFrame( CaptureReadiness::kReadyWait );
    runFrame( Duration{} );
    SW_EXPECT_EQUAL( Internal::findSubjectMeshID( *pSceneManager ), string( "Cube" ) );
}

/** @brief [EditorRenderedThumbnailCacheTest] 다시 해 볼 카드보다 해 본 적이 없는 카드가 먼저입니다 — 콘텐츠가 이어서 바뀌어도 뒤 카드가 굶지 않습니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, UntriedCardComesFirst )
{
    using Internal = EditorRenderedThumbnailCacheTestInternal;
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    const SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    EditorRenderedThumbnailCache cache;
    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    Internal::update( cache, 1 );
    cache.releaseScene(); // 그리다 그만뒀다
    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    (void)cache.findTexture( "Sphere", EditorThumbnailSubject::Mesh );
    Internal::update( cache, 2 );
    SW_EXPECT_EQUAL( Internal::findSubjectMeshID( *pSceneManager ), string( "Sphere" ) );
}

/**
 * @brief [EditorRenderedThumbnailCacheTest] 콘텐츠 번호가 올라도 원본이 그대로인 카드는 다시 해 보지 않고, 그 카드의 원본이 바뀌면 다시 해 봅니다.
 * @details 메시가 없는 프리팹은 조용히 실패로 남는다. 다시 해 보면(실패로 끝난다) 그 프레임에는 "Cube" 가 놓이지 않는다 — 해 본 차례가 "Cube" 보다 앞이라 먼저 뽑힌다.
 */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, OnlyChangedSourcesAreRetried )
{
    using Internal = EditorRenderedThumbnailCacheTestInternal;
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    const SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    const test::ScopedScratchDomain domain;
    const string                    prefabID = Internal::writeEmptyPrefab( domain );
    EditorAssetIndex                index;
    EditorAssetIndexTestAccess::applyText( index, prefabID, "<Prefab/>", FileStat{ 1, 1 } );

    EditorRenderedThumbnailCache cache;
    MonotonicNanoseconds         now{};
    (void)cache.findTexture( prefabID, EditorThumbnailSubject::Prefab );
    cache.update( 1, index, now );
    (void)cache.findTexture( prefabID, EditorThumbnailSubject::Prefab );
    SW_EXPECT_FALSE( cache.hasPendingJobs() );

    // 끝나지 않는 "Cube" 가 시한으로 비킨 다음 프레임에 무엇이 놓이는지로 프리팹이 다시 예약됐는지 본다.
    const auto runFrame = [&cache, &index, &now, &prefabID]( uint64 sourceRevision, Duration elapsed )
    {
        (void)cache.findTexture( prefabID, EditorThumbnailSubject::Prefab );
        (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
        now += elapsed;
        cache.update( sourceRevision, index, now );
    };
    runFrame( 1, Duration{} );
    EditorAssetIndexTestAccess::applyText( index, "game/none/unrelated.xml", "<Data/>", FileStat{ 1, 1 } );
    runFrame( 2, CaptureReadiness::kReadyWait );
    runFrame( 2, Duration{} );
    SW_EXPECT_EQUAL( Internal::findSubjectMeshID( *pSceneManager ), string( "Cube" ) );

    EditorAssetIndexTestAccess::applyText( index, prefabID, "<Prefab/>", FileStat{ 1, 2 } );
    runFrame( 3, CaptureReadiness::kReadyWait );
    runFrame( 3, Duration{} );
    SW_EXPECT_TRUE( Internal::findSubjectMeshID( *pSceneManager ).empty() );
}

/** @brief [EditorRenderedThumbnailCacheTest] 이어서 그려진 프레임이 넉넉해야 확정되고, 그리지 않은 프레임이나 실패 유무가 바뀐 프레임은 처음부터 셉니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, DrawnFramesMustAgreeBeforeTheyComplete )
{
    using Cache = EditorRenderedThumbnailCache;
    Cache::DrawnFrameStreak streak;
    const auto              countFramesToComplete = [&streak]( bool bFailed ) -> uint32
    {
        uint32 frameCount = 1;
        while ( frameCount < 100 && streak.record( true, bFailed ) == false )
        {
            ++frameCount;
        }
        return frameCount;
    };
    SW_EXPECT_FALSE( streak.record( true, false ) );
    SW_EXPECT_FALSE( streak.record( false, false ) );
    SW_EXPECT_EQUAL( countFramesToComplete( false ), Cache::kStableFrameCount + 1 );
    SW_EXPECT_FALSE( streak._bFailed );
    SW_EXPECT_EQUAL( countFramesToComplete( true ), Cache::kStableFrameCount + 1 ); // 앞의 성공을 이어 세지 않는다
    SW_EXPECT_TRUE( streak._bFailed );
}

/** @brief [EditorRenderedThumbnailCacheTest] 모듈이 내려가면 그리던 씬을 놓고, 다시 오르면 끝난 프리팹을 다시 예약합니다. */
SW_TEST_CASE( EditorRenderedThumbnailCacheTest, ModuleReloadReleasesTheSceneAndRetriesPrefabs )
{
    using Internal = EditorRenderedThumbnailCacheTestInternal;
    SW_REQUIRE_NOT_NULL( editor::EditorSubsystem::findEditorScope() );
    const SceneSubsystem* pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
    SW_REQUIRE_NOT_NULL( pSceneManager );
    const size_t                 startCount = pSceneManager->getPreviewScenes().size();
    EditorRenderedThumbnailCache cache;

    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    Internal::update( cache, 1 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount + 1 );
    const engine::ModuleAutoRegisterHeads heads; // 등록할 것이 없는 모듈 — 단계 알림만 낸다
    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( "ThumbnailCacheTestModule", heads ) );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );
    (void)cache.findTexture( "Cube", EditorThumbnailSubject::Mesh );
    Internal::update( cache, 1 );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount + 1 );
    engine::ModuleRegistrationUtil::unregisterModuleTypes( "ThumbnailCacheTestModule" );
    SW_EXPECT_EQUAL( pSceneManager->getPreviewScenes().size(), startCount );
    cache.clear();

    const test::ScopedScratchDomain domain;
    const string                    prefabID = Internal::writeEmptyPrefab( domain );
    (void)cache.findTexture( prefabID, EditorThumbnailSubject::Prefab );
    Internal::update( cache, 1 );
    (void)cache.findTexture( prefabID, EditorThumbnailSubject::Prefab );
    SW_EXPECT_FALSE( cache.hasPendingJobs() ); // 그릴 메시가 없어 실패로 남았다
    SW_REQUIRE_TRUE( engine::ModuleRegistrationUtil::registerModuleTypes( "ThumbnailCacheTestModule", heads ) );
    SW_EXPECT_TRUE( cache.hasPendingJobs() );
    engine::ModuleRegistrationUtil::unregisterModuleTypes( "ThumbnailCacheTestModule" );
}

SW_TEST_FILE_END()
