/**
 * @file FrameRecorderTestAccess.h
 * @brief 테스트가 `FrameRecorder` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#if defined( SW_SHIPPING )
    #error "FrameRecorderTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct FrameRecorderTestAccess @brief `FrameRecorder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FrameRecorderTestAccess
    {
        static bool             shouldDrawHighlightBatch( uint8 passHighlightStyles, const GPUMeshBatch& batch ) { return FrameRecorder::shouldDrawHighlightBatch( passHighlightStyles, batch ); }
        static float32          computeTextureMipBias( uint32 renderHeight, uint32 outputHeight ) { return FrameRecorder::computeTextureMipBias( renderHeight, outputHeight ); }
        static optional<float4> computeRoleTexel( EngineTextureRole role, uint32 width, uint32 height ) { return FrameRecorder::computeRoleTexel( role, width, height ); }
    };
} // namespace sw
