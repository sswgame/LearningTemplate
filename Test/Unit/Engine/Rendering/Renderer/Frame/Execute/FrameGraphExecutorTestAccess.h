/**
 * @file FrameGraphExecutorTestAccess.h
 * @brief 테스트가 `FrameGraphExecutor` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "FrameGraphExecutorTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FrameGraphExecutorTestAccess @brief `FrameGraphExecutor` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FrameGraphExecutorTestAccess
    {
        static constexpr const utf8* kShouldDrawHighlightBatch = "shouldDrawHighlightBatch";
        static constexpr const utf8* kComputeTextureMipBias = "computeTextureMipBias";
        static constexpr const utf8* kComputeRoleTexel = "computeRoleTexel";

        static bool             shouldDrawHighlightBatch( uint8 passHighlightStyles, const GPUMeshBatch& batch ) { return test::ReflectedMethod<bool( uint8, const GPUMeshBatch& )>::callStatic<FrameGraphExecutor>( kShouldDrawHighlightBatch, passHighlightStyles, batch ); }
        static float32          computeTextureMipBias( uint32 renderHeight, uint32 outputHeight ) { return test::ReflectedMethod<float32( uint32, uint32 )>::callStatic<FrameGraphExecutor>( kComputeTextureMipBias, renderHeight, outputHeight ); }
        static optional<float4> computeRoleTexel( EngineTextureRole role, uint32 width, uint32 height ) { return test::ReflectedMethod<optional<float4>( EngineTextureRole, uint32, uint32 )>::callStatic<FrameGraphExecutor>( kComputeRoleTexel, role, width, height ); }
    };
} // namespace sw
