/**
 * @file WaterBodyComponentTestAccess.h
 * @brief 테스트가 `WaterBodyComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "WaterBodyComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct WaterBodyComponentTestAccess @brief `WaterBodyComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WaterBodyComponentTestAccess
    {
        static constexpr const utf8* kBakedSurfaceField = "_bakedSurface";
        static constexpr const utf8* kBakedSectionField = "_bakedSection";
        static constexpr const utf8* kFlowObstacleField = "_listFlowObstacle";
        static constexpr const utf8* kRebuildSurface = "rebuildSurface";
        static constexpr const utf8* kTryComputeSurfaceHeight = "tryComputeSurfaceHeight";
        static constexpr const utf8* kIsUnderwater = "isUnderwater";
        static constexpr const utf8* kContainsPosition = "containsPosition";
        static constexpr const utf8* kGetWaveVectors = "getWaveVectors";
        static constexpr const utf8* kComputeOceanCenter = "computeOceanCenter";

        static const AssetRef<MeshAssetFormat>& getBakedSurface( const WaterBodyComponent& self ) { return test::ReflectedFieldRead::readReference<AssetRef<MeshAssetFormat>>( self, kBakedSurfaceField ); }
        static const hashed_string&             getBakedSection( const WaterBodyComponent& self ) { return test::ReflectedFieldRead::readReference<hashed_string>( self, kBakedSectionField ); }
        static void setFlowObstacle( WaterBodyComponent& self, const WaterFlowObstacle& obstacle ) { test::ReflectedFieldRead::edit<vector<WaterFlowObstacle>>( self, kFlowObstacleField ) = { obstacle }; }
        static void                             rebuildSurface( WaterBodyComponent& self ) { test::ReflectedMethod<void()>::call( self, kRebuildSurface ); }
        static bool                             tryComputeSurfaceHeight( const WaterBodyComponent& self, float32 worldX, float32 worldZ, float32& outHeight, float32 time = -1.0f ) { return test::ReflectedMethod<bool( float32, float32, float32&, float32 )>::call( self, kTryComputeSurfaceHeight, worldX, worldZ, outHeight, time ); }
        static bool                             isUnderwater( const WaterBodyComponent& self, const float3& worldPosition, float32& outDepth ) { return test::ReflectedMethod<bool( const float3&, float32& )>::call( self, kIsUnderwater, worldPosition, outDepth ); }
        static bool                             containsPosition( const WaterBodyComponent& self, float32 worldX, float32 worldZ ) { return test::ReflectedMethod<bool( float32, float32 )>::call( self, kContainsPosition, worldX, worldZ ); }

        template <typename Object, typename... Args>
        static decltype( auto ) getWaveVectors( Object& self, Args&&... args )
        {
            return test::ReflectedMethod<void( float4 ( & )[WaterWaveMath::kMaxWaveCount] )>::call( self, kGetWaveVectors, std::forward<Args>( args )... );
        }
        static float3 computeOceanCenter( const WaterBodyComponent& self, const float3& viewPosition ) { return test::ReflectedMethod<float3( const float3& )>::call( self, kComputeOceanCenter, viewPosition ); }
    };
} // namespace sw
