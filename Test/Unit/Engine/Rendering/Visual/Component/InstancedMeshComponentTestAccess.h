/**
 * @file InstancedMeshComponentTestAccess.h
 * @brief 테스트가 `InstancedMeshComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Rendering/Visual/Component/InstancedMeshComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "InstancedMeshComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct InstancedMeshComponentTestAccess @brief `InstancedMeshComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct InstancedMeshComponentTestAccess
    {
        static constexpr const utf8* kRenderFlagsField = "_renderFlags";
        static constexpr const utf8* kListInstanceField = "_listInstance";
        static constexpr const utf8* kListPartField = "_listPart";
        static constexpr const utf8* kMeshIDField = "_meshID";
        static constexpr const utf8* kSectionNameField = "_sectionName";
        static constexpr const utf8* kIsBatchProperty = "isBatchProperty";
        static constexpr const utf8* kMakeLocalMatrix = "makeLocalMatrix";

        static const PrimitiveRenderFlags&           getRenderFlags( const InstancedMeshComponent& self ) { return test::ReflectedFieldRead::readReference<PrimitiveRenderFlags>( self, kRenderFlagsField ); }
        static const vector<InstancedMeshTransform>& getInstances( const InstancedMeshComponent& self ) { return test::ReflectedFieldRead::readReference<vector<InstancedMeshTransform>>( self, kListInstanceField ); }
        static const vector<HLODMeshPart>&           getParts( const InstancedMeshComponent& self ) { return test::ReflectedFieldRead::readReference<vector<HLODMeshPart>>( self, kListPartField ); }
        static const string&                         getMeshID( const InstancedMeshComponent& self ) { return test::ReflectedFieldRead::readReference<AssetRef<MeshAssetFormat>>( self, kMeshIDField ).path(); }
        static hashed_string                         getSectionName( const InstancedMeshComponent& self ) { return test::ReflectedFieldRead::readReference<hashed_string>( self, kSectionNameField ); }
        static bool                                  isBatchProperty( const InstancedMeshComponent& self, PropertyName propertyName ) { return test::ReflectedMethod<bool( PropertyName )>::call( self, kIsBatchProperty, propertyName ); }
        static float4x4                              makeLocalMatrix( const InstancedMeshTransform& transform ) { return test::ReflectedMethod<float4x4( const InstancedMeshTransform& )>::callStatic<InstancedMeshComponent>( kMakeLocalMatrix, transform ); }
    };
} // namespace sw
