// InstancedMeshComponentTest — 인스펙터에서 바꾼 칸 가운데 배치를 다시 짓게 하는 칸을 리플렉션 등록으로 가른다. 컴포넌트만 만든다(nogpu).
#include "pch.h"

#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Visual/Component/HLODMeshComponent.h"
#include "Engine/Visual/Component/InstancedMeshComponent.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

/**
 * @brief [InstancedMeshComponentTest] 배치 칸(인스턴스 · 렌더 플래그, HLOD 의 부품)만 다시 짓고, 기반 칸(트랜스폼 · 활성)은 다시 짓지 않는다
 * @details 변이: 모든 칸에서 다시 지으면 인스펙터에서 위치를 끌 때마다 배치 · 머티리얼을 놓고 다시 잡는다.
 */
SW_TEST_CASE( InstancedMeshComponentTest, OnlyBatchPropertiesRebuild )
{
    const InstancedMeshComponent instanced;
    SW_EXPECT_TRUE( instanced.isBatchProperty( hashed_string( "_listInstance" ) ) );
    SW_EXPECT_TRUE( instanced.isBatchProperty( hashed_string( "_renderFlags" ) ) );
    uint32 baseCount = 0;
    SceneComponent::StaticType()->forEachProperty( [&]( const PropertyInfo& property )
    {
        ++baseCount;
        SW_EXPECT_FALSE( instanced.isBatchProperty( property._name ) );
    }, true );
    SW_EXPECT_TRUE( baseCount > 0 );

    const HLODMeshComponent hlod;
    SW_EXPECT_TRUE( hlod.isBatchProperty( hashed_string( "_listPart" ) ) );
    SW_EXPECT_TRUE( hlod.isBatchProperty( hashed_string( "_meshID" ) ) );
}
