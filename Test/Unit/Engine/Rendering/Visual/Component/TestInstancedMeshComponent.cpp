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
#include "Unit/Engine/Rendering/Visual/Component/InstancedMeshComponentTestAccess.h"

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
    SW_EXPECT_TRUE( InstancedMeshComponentTestAccess::isBatchProperty( *pInstance, PropertyName::fromData( hashed_string( "_listInstance" ) ) ) );
    SW_EXPECT_TRUE( InstancedMeshComponentTestAccess::isBatchProperty( *pInstance, PropertyName::fromData( hashed_string( "_renderFlags" ) ) ) );
    SW_EXPECT_TRUE( InstancedMeshComponentTestAccess::isBatchProperty( *pInstance, PropertyName::fromData( hashed_string( "_listPart" ) ) ) );
    SW_EXPECT_TRUE( InstancedMeshComponentTestAccess::isBatchProperty( *pInstance, PropertyName::fromData( hashed_string( "_meshID" ) ) ) );
    uint32 baseCount = 0;
    SceneComponent::StaticType()->forEachProperty( [&]( const PropertyInfo& property )
    {
        ++baseCount;
        SW_EXPECT_FALSE( InstancedMeshComponentTestAccess::isBatchProperty( *pInstance, property.getPropertyName() ) );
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

/**
 * @brief [InstancedMeshComponentTest] 수를 맞춘 옮기기는 모자란 칸을 크기 0 으로 채우고 넘는 것을 버려 늘 같은 수를 낸다
 * @details 변이: 채우지 않으면 프레임마다 수가 달라져 `moveInstances` 가 배치를 다시 짓는다.
 */
SW_TEST_CASE( InstancedMeshComponentTest, PaddedMoveKeepsTheInstanceCount )
{
    GameObjectManager       manager;
    GameObject*             pObject   = manager.createGameObject( hashed_string( "Batch" ) );
    InstancedMeshComponent* pInstance = pObject->addComponent<InstancedMeshComponent>();
    SW_REQUIRE_NOT_NULL( pInstance );
    InstancedMeshTransform shown;
    shown._position = float3{ 1.0f, 2.0f, 3.0f };
    pInstance->setInstances( "Cube", "", hashed_string{}, vector<InstancedMeshTransform>{} ); // 메시가 있어야 배치를 짓는다
    pInstance->moveInstancesPadded( vector<InstancedMeshTransform>{ shown }, 3 );
    SW_REQUIRE_EQUAL( size_t{ 3 }, InstancedMeshComponentTestAccess::getInstances( *pInstance ).size() );
    SW_EXPECT_TRUE( InstancedMeshComponentTestAccess::getInstances( *pInstance )[0]._scale == float3( 1.0f, 1.0f, 1.0f ) );
    SW_EXPECT_TRUE( InstancedMeshComponentTestAccess::getInstances( *pInstance )[1]._scale == float3( 0.0f, 0.0f, 0.0f ) );
    SW_EXPECT_TRUE( InstancedMeshComponentTestAccess::getInstances( *pInstance )[2]._scale == float3( 0.0f, 0.0f, 0.0f ) );

    pInstance->moveInstancesPadded( vector<InstancedMeshTransform>{ shown, shown, shown, shown }, 3 );
    SW_EXPECT_EQUAL( size_t{ 3 }, InstancedMeshComponentTestAccess::getInstances( *pInstance ).size() );
}

SW_TEST_FILE_END()
