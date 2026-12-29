/**
 * @file WaterBodyComponentTestAccess.h
 * @brief 테스트가 `WaterBodyComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"

#if defined( SW_SHIPPING )
    #error "WaterBodyComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct WaterBodyComponentTestAccess @brief `WaterBodyComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WaterBodyComponentTestAccess
    {
        static const AssetRef<MeshAssetFormat>& getBakedSurface( const WaterBodyComponent& self ) { return self._bakedSurface; }
        static const hashed_string&             getBakedSection( const WaterBodyComponent& self ) { return self._bakedSection; }
        static void                             setFlowObstacle( WaterBodyComponent& self, const WaterFlowObstacle& obstacle ) { self._listFlowObstacle = { obstacle }; }
        static void                             rebuildSurface( WaterBodyComponent& self ) { self.rebuildSurface(); }
        static bool                             tryComputeSurfaceHeight( const WaterBodyComponent& self, float32 worldX, float32 worldZ, float32& outHeight, float32 time = -1.0f ) { return self.tryComputeSurfaceHeight( worldX, worldZ, outHeight, time ); }
        static bool                             isUnderwater( const WaterBodyComponent& self, const float3& worldPosition, float32& outDepth ) { return self.isUnderwater( worldPosition, outDepth ); }
        static bool                             containsPosition( const WaterBodyComponent& self, float32 worldX, float32 worldZ ) { return self.containsPosition( worldX, worldZ ); }

        template <typename Object, typename... Args>
        static decltype( auto ) getWaveVectors( Object& self, Args&&... args )
        {
            return self.getWaveVectors( std::forward<Args>( args )... );
        }
        static float3 computeOceanCenter( const WaterBodyComponent& self, const float3& viewPosition ) { return self.computeOceanCenter( viewPosition ); }
    };
} // namespace sw
