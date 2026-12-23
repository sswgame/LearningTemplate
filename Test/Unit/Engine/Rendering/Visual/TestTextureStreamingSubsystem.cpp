// TextureStreamingSystemTest — 텍스처 밉 요청 서비스의 프레임 일이 다음 프레임 · 적용 · 씬 비우기에서 합류한다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/FrameJob.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/View/LODTestView.h"

SW_TEST_FILE_BEGIN( TestTextureStreamingSubsystem )

using namespace sw;

/**
 * @brief [TextureStreamingSystemTest] 서비스 갱신이 넘긴 재기는 프레임 끝에 남고, 적용(`completeFrameJob`)과 씬 비우기가 합류한다
 * @details 변이: 같은 프레임에 합류하면 첫 단언이, 적용이나 씬 비우기가 `FrameJob::finish` 를 부르지 않으면 뒤 단언이 진다. 서브시스템 형식은 .cpp 안이라 이름으로 찾는다.
 */
SW_TEST_CASE( TextureStreamingSystemTest, ApplyAndSceneClearJoinTheLaunchedMeasure )
{
    GameObjectManager manager;
    manager.getSubsystem<MeshLODSubsystem>().setViews( vector<LODView>{ test::LODTestView::make() } );

    ISceneSubsystem*           pService = nullptr;
    const SubsystemCollection& scope    = manager.getSceneScope();
    for ( uint32 index = 0; index < scope.getSubsystemCount(); ++index )
    {
        Subsystem& subsystem = scope.getSubsystem( index );
        if ( string_view{ subsystem.getSubsystemName() } == "TextureStreamingSubsystem" )
            pService = static_cast<ISceneSubsystem*>( &subsystem ); // 씬 범위에는 씬 서브시스템만 있다
    }
    SW_REQUIRE_NOT_NULL( pService );
    FrameJob* pJob = pService->findFrameJob();
    SW_REQUIRE_NOT_NULL( pJob );

    manager.update( GameSeconds{ 0.0f } ); // 프레임 경로: `FlushEnd` 에 넘기고 다음 프레임의 `FlushEnd` 앞에서 마친다
    SW_EXPECT_TRUE( pJob->isPending() );
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pJob->isPending() );
    manager.clear();
    SW_EXPECT_FALSE( pJob->isPending() );

    pService->update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( pJob->isPending() );
    pService->completeFrameJob();
    SW_EXPECT_FALSE( pJob->isPending() );

    pService->update( GameSeconds{ 0.0f } );
    pService->onSceneCleared();
    SW_EXPECT_FALSE( pJob->isPending() );
}

SW_TEST_FILE_END()
