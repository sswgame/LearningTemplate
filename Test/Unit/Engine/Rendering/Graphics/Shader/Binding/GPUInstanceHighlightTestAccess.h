/**
 * @file GPUInstanceHighlightTestAccess.h
 * @brief 테스트가 `GPUInstanceHighlight` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Binding/GPUInstanceHighlight.h"

#if defined( SW_SHIPPING )
    #error "GPUInstanceHighlightTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GPUInstanceHighlightTestAccess @brief `GPUInstanceHighlight` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUInstanceHighlightTestAccess
    {
        static float32 getOpacity( uint32 packed ) { return static_cast<float32>( packed >> GPUInstanceHighlight::kOpacityShift ) / static_cast<float32>( GPUInstanceHighlight::kOpacityMax ); }
        static uint32  pack( InstanceHighlightStyle style, const float3& color, float32 opacity = 1.0f ) { return GPUInstanceHighlight::pack( InstanceHighlight{ style, color, opacity } ); }
    };
} // namespace sw
