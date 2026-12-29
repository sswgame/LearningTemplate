// NavMeshObstacleScaleTest — 회전한 오브젝트의 장애물 크기가 저작 크기 × 배율 그대로다(행렬 축 길이의 반올림 차이가 들지 않는다). 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNavMeshObstacleScale )

using namespace sw;

/**
 * @brief [NavMeshObstacleScaleTest] 회전하고 배율이 2 인 상자 장애물의 캐시 반 크기가 정확히 저작 값의 두 배다
 * @details 회전한 월드 행렬의 축 길이는 몇 ulp 흔들려(2 가 1.9999999) 같은 장애물이 회전에 따라 다른 크기로 뚫렸다. 회전 셋 가운데 하나라도 흔들리면 고치기 전 코드에서 진다.
 */
SW_TEST_CASE( NavMeshObstacleScaleTest, RotatedObstacleKeepsExactExtents )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Barrel" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    SceneComponent* pRoot = pObject->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pRoot );
    NavMeshObstacleComponent* pObstacle = pObject->addComponent<NavMeshObstacleComponent>();
    SW_REQUIRE_NOT_NULL( pObstacle );
    pObstacle->setHalfExtents( float3{ 0.5f, 0.75f, 0.25f } );
    pRoot->setLocalScale( float3{ 2.0f, 2.0f, 2.0f } );
    const float3 arrRotation[] = {
        float3{ 0.3f,  0.7f, 1.1f},
        float3{-2.0f,  0.4f, 2.9f},
        float3{ 1.3f, -0.9f, 0.2f}
    };
    for ( const float3& euler : arrRotation )
    {
        pRoot->setLocalRotation( euler );
        NavCacheObstacleDesc desc{};
        SW_REQUIRE_TRUE( pObstacle->tryMakeCacheObstacle( desc ) );
        SW_EXPECT_TRUE( desc._halfExtents._x == 1.0f && desc._halfExtents._y == 1.5f && desc._halfExtents._z == 0.5f );
    }
}

SW_TEST_FILE_END()
