/**
 * @file ReflectionProbeAssetTestAccess.h
 * @brief 테스트가 `ReflectionProbeAsset` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ReflectionProbeAssetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ReflectionProbeAssetTestAccess @brief `ReflectionProbeAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectionProbeAssetTestAccess
    {
        static constexpr const utf8* kFilterOwnRoughnessLevels = "filterOwnRoughnessLevels";

        static constexpr const utf8* kSampleLevel = "sampleLevel";
        static constexpr const utf8* kComputeTexelIndex = "computeTexelIndex";
        static constexpr const utf8* kMakeBytes = "makeBytes";
        static constexpr const utf8* kReadFromBytes = "readFromBytes";

        static float3         sampleLevel( const ReflectionProbeAsset& self, uint32 level, const float3& direction ) { return test::ReflectedMethod<float3( uint32, const float3& )>::call( self, kSampleLevel, level, direction ); }
        static uint32         computeTexelIndex( const ReflectionProbeAsset& self, uint32 level, uint32 x, uint32 y ) { return test::ReflectedMethod<uint32( uint32, uint32, uint32 )>::call( self, kComputeTexelIndex, level, x, y ); }
        static expected<void> filterRoughnessLevels( ReflectionProbeAsset& self, uint32 sampleCount, uint32 mipCount ) { return test::ReflectedMethod<expected<void>( uint32, uint32 )>::call( self, kFilterOwnRoughnessLevels, sampleCount, mipCount ); }
        static void           makeBytes( const ReflectionProbeAsset& self, vector<uint8>& outBytes ) { test::ReflectedMethod<void( vector<uint8>& )>::call( self, kMakeBytes, outBytes ); }
        static expected<void> readFromBytes( ReflectionProbeAsset& self, const uint8* pData, size_t size ) { return test::ReflectedMethod<expected<void>( const uint8*, size_t )>::call( self, kReadFromBytes, pData, size ); }
    };
} // namespace sw
