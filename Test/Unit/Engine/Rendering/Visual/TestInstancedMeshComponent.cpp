// InstancedMeshComponentTest — 배치를 다시 짓게 하는 칸(리플렉션 등록)과 배치 항목에 적는 값. 디바이스 없이 돈다(nogpu).
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestInstancedMeshComponent )

using namespace sw;

/**
 * @brief [InstancedMeshComponentTest] 배치 칸(인스턴스 · 렌더 플래그 · HLOD 부품)만 다시 짓고, 기반 칸(트랜스폼 · 활성)은 다시 짓지 않는다
 * @details 변이: 모든 칸에서 다시 지으면 인스펙터에서 위치를 끌 때마다 배치 · 머티리얼을 놓고 다시 잡는다.
 *          컴포넌트는 오브젝트에 붙여 만든다. 동적 형식(`Component::getTypeInfo`)은 붙일 때 정해지고, 직접 만든 컴포넌트는 형식이 없다.
 */
SW_TEST_CASE( InstancedMeshComponentTest, OnlyBatchPropertiesRebuild )
{
    GameObjectManager             manager;
    GameObject*                   pObject   = manager.createGameObject( hashed_string( "Batch" ) );
    const InstancedMeshComponent* pInstance = pObject->addComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pInstance );
    SW_EXPECT_TRUE( pInstance->isBatchProperty( PropertyName::fromData( hashed_string( "_listInstance" ) ) ) );
    SW_EXPECT_TRUE( pInstance->isBatchProperty( PropertyName::fromData( hashed_string( "_renderFlags" ) ) ) );
    SW_EXPECT_TRUE( pInstance->isBatchProperty( PropertyName::fromData( hashed_string( "_listPart" ) ) ) );
    SW_EXPECT_TRUE( pInstance->isBatchProperty( PropertyName::fromData( hashed_string( "_meshID" ) ) ) );
    uint32 baseCount = 0;
    SceneComponent::StaticType()->forEachProperty( [&]( const PropertyInfo& property )
    {
        ++baseCount;
        SW_EXPECT_FALSE( pInstance->isBatchProperty( property.getPropertyName() ) );
    } );
    SW_EXPECT_TRUE( baseCount > 0 );
}

/**
 * @brief [InstancedMeshComponentTest] 배치 항목의 반지름은 인스턴스 스케일을 곱하지 않은 메시 반지름이다 — 스케일은 빌더가 항목 행렬에서 곱한다
 * @details 변이: 컴포넌트가 스케일을 곱해 적으면 스케일이 두 번 걸려, 줄인 인스턴스가 화면 가장자리와 화면 크기 문턱에서 빠진다.
 */
SW_TEST_CASE( InstancedMeshComponentTest, EntryRadiusIsNotPreScaled )
{
    GameObjectManager       manager;
    GameObject*             pObject   = manager.createGameObject( hashed_string( "Batch" ) );
    InstancedMeshComponent* pInstance = pObject->addComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pInstance );
    InstancedMeshTransform transform;
    transform._scale = float3{ 0.25f, 0.25f, 0.25f };
    pInstance->setInstances( "Cube", "", hashed_string{}, vector<InstancedMeshTransform>{ transform } );

    const vector<PrimitiveInstanceEntry>& listEntry = manager.getPrimitiveRegistry().getInstanceEntries();
    SW_REQUIRE_FALSE( listEntry.empty() );
    const MeshInstanceBatch* pBatch = listEntry[0]._pBatch;
    SW_REQUIRE_NOT_NULL( pBatch );
    const Mesh* pMesh = pBatch->getRawMesh();
    SW_REQUIRE_NOT_NULL( pMesh );
    SW_EXPECT_EQUAL( pMesh->getBoundingRadius() + pMesh->getLocalBoundsCenter().getLength(), pBatch->getEntry( 0 )._localBoundsRadius );
}

SW_TEST_FILE_END()
