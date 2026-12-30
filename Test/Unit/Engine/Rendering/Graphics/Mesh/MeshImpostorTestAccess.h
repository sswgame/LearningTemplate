/**
 * @file MeshImpostorTestAccess.h
 * @brief 테스트가 `MeshImpostor` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Mesh/MeshImpostor.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MeshImpostorTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MeshImpostorTestAccess @brief `MeshImpostor` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshImpostorTestAccess
    {
        static constexpr const utf8* kGetAtlasSize = "getAtlasSize";
        static constexpr const utf8* kGetMipCount = "getMipCount";
        static constexpr const utf8* kComputeFrameDirection = "computeFrameDirection";
        static constexpr const utf8* kDecodeHemisphereOctahedral = "decodeHemisphereOctahedral";

        static uint32 getAtlasSize( const MeshImpostor& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetAtlasSize ); }
        static uint32 getMipCount( const MeshImpostor& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetMipCount ); }
        static float3 computeFrameDirection( const MeshImpostor& self, uint32 frameX, uint32 frameY ) { return test::ReflectedMethod<float3( uint32, uint32 )>::call( self, kComputeFrameDirection, frameX, frameY ); }
        static float3 decodeHemisphereOctahedral( const float2& uv ) { return test::ReflectedMethod<float3( const float2& )>::callStatic<MeshImpostor>( kDecodeHemisphereOctahedral, uv ); }
    };
} // namespace sw
