#include "pch.h"

#include "Core/Math/AABB.h"

#include "Dev/Tools/Client/Capture/SceneCapture.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSceneCapture )

using namespace sw;

/** @brief [SceneCaptureTest] 씬의 보이는 메시 상자(`SceneCapture::tryComputeVisibleBounds`)는 보이는 메시를 모두 덮고, 감춘 메시와 메시를 받지 못한 컴포넌트는 세지 않습니다. */
SW_TEST_CASE( SceneCaptureTest, VisibleBoundsCoverShownMeshes )
{
    GameObjectManager manager;
    AABB              bounds;
    SW_EXPECT_FALSE( SceneCapture::tryComputeVisibleBounds( manager, bounds ) );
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
    SW_REQUIRE_TRUE( SceneCapture::tryComputeVisibleBounds( manager, bounds ) );
    SW_EXPECT_NEAR( bounds.getCenter()._x, 1.0f, 0.001f );
    SW_EXPECT_NEAR( bounds.getExtents()._x, 3.5f, 0.001f );
}

SW_TEST_FILE_END()
