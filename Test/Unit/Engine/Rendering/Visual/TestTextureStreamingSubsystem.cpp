// TextureStreamingSystemTest — 텍스처 밉 요청 서비스의 프레임 일이 다음 프레임 · 적용 · 씬 비우기에서 합류한다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/View/LODView.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/Rendering/Visual/MeshLODSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Mesh/MeshTestShapes.h"
#include "Unit/Engine/Rendering/Graphics/View/LODTestView.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"

SW_TEST_FILE_BEGIN( TestTextureStreamingSubsystem )

using namespace sw;

namespace
{
    struct TextureStreamingSubsystemTestInternal
    {
        /** @brief 텍스처 스트리밍 서브시스템입니다. 형식이 .cpp 안이라 이름으로 찾는다(씬 범위에는 씬 서브시스템만 있다). */
        static ISceneSubsystem* findService( GameObjectManager& manager )
        {
            const SubsystemCollection& scope = manager.getSceneScope();
            for ( uint32 index = 0; index < scope.getSubsystemCount(); ++index )
            {
                Subsystem& subsystem = scope.getSubsystem( index );
                if ( string_view{ subsystem.getSubsystemName() } == "TextureStreamingSubsystem" )
                    return static_cast<ISceneSubsystem*>( &subsystem );
            }
            return nullptr;
        }
    };
} // namespace

/**
 * @brief [TextureStreamingSystemTest] 서비스 갱신이 넘긴 재기는 프레임 끝에 남고, 적용(`completeFrameJob`)과 씬 비우기가 합류한다
 * @details 변이: 같은 프레임에 합류하면 첫 단언이, 적용이나 씬 비우기가 `FrameJob::finish` 를 부르지 않으면 뒤 단언이 진다.  */
SW_TEST_CASE( TextureStreamingSystemTest, ApplyAndSceneClearJoinTheLaunchedMeasure )
{
    GameObjectManager manager;
    manager.getSubsystem<MeshLODSubsystem>().setViews( vector<LODView>{ test::LODTestView::make() } );

    ISceneSubsystem* const pService = TextureStreamingSubsystemTestInternal::findService( manager );
    SW_REQUIRE_NOT_NULL( pService );
    FrameJob* pJob = pService->findFrameJob();
    SW_REQUIRE_NOT_NULL( pJob );

    manager.update( GameSeconds{ 0.0f } ); // 프레임 경로: `FlushEnd` 에 넘기고 다음 프레임의 `FlushEnd` 앞에서 마친다
    SW_EXPECT_TRUE( pJob->isPending() );
    manager.update( GameSeconds{ 0.0f } );
    SW_EXPECT_TRUE( pJob->isPending() );
    manager.clear( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_FALSE( pJob->isPending() );

    pService->update( GameSeconds{ 0.0f } );
    SW_REQUIRE_TRUE( pJob->isPending() );
    pService->completeFrameJob();
    SW_EXPECT_FALSE( pJob->isPending() );

    pService->update( GameSeconds{ 0.0f } );
    pService->onSceneCleared();
    SW_EXPECT_FALSE( pJob->isPending() );
}

/**
 * @brief [TextureStreamingSystemTest] 재기 일이 남은 동안 대표 칸(머티리얼을 쓰는 첫 컴포넌트)을 지우고 남은 컴포넌트의 머티리얼을 바꿔도, 일이 잰 머티리얼은 합류까지 살아 있다
 * @details 변이: 입력이 머티리얼을 생포인터로 들면 옛 머티리얼이 그 자리에서 놓여 `expired` 단언이 지고, 알리기가 놓인 객체를 읽는다.
 */
SW_TEST_CASE( TextureStreamingSystemTest, PendingMeasureKeepsMaterialAcrossSwapAndRemoval )
{
    shared_ptr<Material>       oldMaterial = Material::create(); // 컴포넌트가 생포인터로 쥐므로 매니저보다 오래 산다
    const shared_ptr<Material> newMaterial = Material::create();
    const weak_ptr<Material>   oldWatch    = oldMaterial;

    GameObjectManager manager;
    manager.getSubsystem<MeshLODSubsystem>().setViews( vector<LODView>{ test::LODTestView::make() } );

    GameObject* pFirst  = manager.createGameObject( hashed_string( "First" ) );
    GameObject* pSecond = manager.createGameObject( hashed_string( "Second" ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    MeshComponent* pFirstMesh  = pFirst->addComponent<MeshComponent>();
    MeshComponent* pSecondMesh = pSecond->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pFirstMesh );
    SW_REQUIRE_NOT_NULL( pSecondMesh );
    pFirstMesh->setMesh( test::MeshTestShapes::makeTriangle() );
    pSecondMesh->setMesh( test::MeshTestShapes::makeTriangle() );
    pFirstMesh->setMaterial( oldMaterial.get() );
    pSecondMesh->setMaterial( oldMaterial.get() );

    manager.update( GameSeconds{ 0.0f } ); // 메시 사본을 맞추고 재기를 넘긴다
    ISceneSubsystem* const pService = TextureStreamingSubsystemTestInternal::findService( manager );
    SW_REQUIRE_NOT_NULL( pService );
    SW_REQUIRE_TRUE( pService->findFrameJob()->isPending() );

    SW_REQUIRE_TRUE( pFirst->removeComponent( pFirstMesh ) );
    pSecondMesh->setMaterial( newMaterial.get() );
    oldMaterial.reset();
    SW_EXPECT_FALSE( oldWatch.expired() );

    pService->completeFrameJob();
    SW_EXPECT_FALSE( pService->findFrameJob()->isPending() );
    pService->onSceneCleared(); // 입력을 비운다
    SW_EXPECT_TRUE( oldWatch.expired() );
}

SW_TEST_FILE_END()
