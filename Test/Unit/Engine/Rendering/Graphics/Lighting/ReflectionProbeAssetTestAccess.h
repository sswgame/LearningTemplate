/**
 * @file ReflectionProbeAssetTestAccess.h
 * @brief 테스트가 `ReflectionProbeAsset` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"

#if defined( SW_SHIPPING )
    #error "ReflectionProbeAssetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ReflectionProbeAssetTestAccess @brief `ReflectionProbeAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectionProbeAssetTestAccess
    {
        static float3         sampleLevel( const ReflectionProbeAsset& self, uint32 level, const float3& direction ) { return self.sampleLevel( level, direction ); }
        static uint32         computeTexelIndex( const ReflectionProbeAsset& self, uint32 level, uint32 x, uint32 y ) { return self.computeTexelIndex( level, x, y ); }
        static expected<void> filterRoughnessLevels( ReflectionProbeAsset& self, uint32 sampleCount, uint32 mipCount ) { return self.filterRoughnessLevels( sampleCount, mipCount ); }
        static void           makeBytes( const ReflectionProbeAsset& self, vector<uint8>& outBytes ) { self.makeBytes( outBytes ); }
        static expected<void> readFromBytes( ReflectionProbeAsset& self, const uint8* pData, size_t size ) { return self.readFromBytes( pData, size ); }
    };
} // namespace sw
