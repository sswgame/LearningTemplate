/**
 * @file RHIShaderRequestTestAccess.h
 * @brief 테스트가 `RHIShaderRequest` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/System/Config/RHIBackend.h"

#if defined( SW_SHIPPING )
    #error "RHIShaderRequestTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RHIShaderRequestTestAccess @brief `RHIShaderRequest` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RHIShaderRequestTestAccess
    {
        static RHIGraphicsShaderRequest resolveGraphics( const RHIPipelineStateDesc& desc, RHIBackend targetFormat, const RHICapabilities& capabilities ) { return RHIShaderRequest::resolveGraphics( desc, targetFormat, capabilities ); }
        static uint32                   computeConsumedVertexAttributeMask( const ShaderReflectionData& vertexReflection ) { return RHIShaderRequest::computeConsumedVertexAttributeMask( vertexReflection ); }
        static uint32                   toVertexSlotMask( uint32 attributeMask ) { return RHIShaderRequest::toVertexSlotMask( attributeMask ); }
    };
} // namespace sw
