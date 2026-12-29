/**
 * @file MeshImpostorTestAccess.h
 * @brief 테스트가 `MeshImpostor` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"

#if defined( SW_SHIPPING )
    #error "MeshImpostorTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MeshImpostorTestAccess @brief `MeshImpostor` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshImpostorTestAccess
    {
        static uint32 getAtlasSize( const MeshImpostor& self ) { return self.getAtlasSize(); }
        static uint32 getMipCount( const MeshImpostor& self ) { return self.getMipCount(); }
        static float3 computeFrameDirection( const MeshImpostor& self, uint32 frameX, uint32 frameY ) { return self.computeFrameDirection( frameX, frameY ); }
        static float3 decodeHemisphereOctahedral( const float2& uv ) { return MeshImpostor::decodeHemisphereOctahedral( uv ); }
    };
} // namespace sw
