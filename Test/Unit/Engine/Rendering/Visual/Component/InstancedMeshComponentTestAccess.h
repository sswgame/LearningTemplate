/**
 * @file InstancedMeshComponentTestAccess.h
 * @brief 테스트가 `InstancedMeshComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"

#if defined( SW_SHIPPING )
    #error "InstancedMeshComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InstancedMeshComponentTestAccess @brief `InstancedMeshComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InstancedMeshComponentTestAccess
    {
        static const PrimitiveRenderFlags&           getRenderFlags( const InstancedMeshComponent& self ) { return self._renderFlags; }
        static const vector<InstancedMeshTransform>& getInstances( const InstancedMeshComponent& self ) { return self._listInstance; }
        static const string&                         getMeshID( const InstancedMeshComponent& self ) { return self._meshID.path(); }
        static hashed_string                         getSectionName( const InstancedMeshComponent& self ) { return self._sectionName; }
        static bool                                  isBatchProperty( const InstancedMeshComponent& self, PropertyName propertyName ) { return self.isBatchProperty( propertyName ); }
        static float4x4                              makeLocalMatrix( const InstancedMeshTransform& transform ) { return InstancedMeshComponent::makeLocalMatrix( transform ); }
    };
} // namespace sw
