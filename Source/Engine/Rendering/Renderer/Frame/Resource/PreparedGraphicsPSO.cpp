#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/PreparedGraphicsPSO.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"

namespace sw
{
    void PreparedGraphicsPSO::prepare( const IRHIDevice& device, const RHIPipelineStateDesc& desc, ShaderBindingLayoutCache& layoutCache )
    {
        _bCompiled = device.compilePipelineStages( desc, _stages );
        // 컴파일 뒤에 진 앞단(정점 리플렉션 · 장치 기능 검증)도 레이아웃을 싣는다 — 머티리얼 구조가 바뀌었는지 알아야 옛 PSO 로 되돌릴지 정한다(`RenderPSOCache::restore*PSO`).
        const bool bPixelReady  = desc._pixelShaderPath.empty() || _stages._pixel.isPresent();
        const bool bStagesReady = _stages._vertex.isPresent() && bPixelReady;
        const bool bNeedsLayout = _bCompiled || bStagesReady;
        _pLayout                = bNeedsLayout ? &layoutCache.getOrCreate( desc, device.getBackendType(), device.getCapabilities() ) : nullptr;
    }

    RHIPipelineState PreparedGraphicsPSO::create( IRHIDevice& device ) const
    {
        RHIPipelineState pso;
        if ( _bCompiled == false )
            return pso;
        SW_PROFILE_SCOPE( "RT.PSO.create" );
        (void)pso.createGraphics( device, _stages ); // 실패는 부르는 쪽이 쓰임과 함께 알린다
        return pso;
    }

    PreparedGraphicsPSO PreparedGraphicsPSO::makeForColorFormat( const RHIFormat format ) const
    {
        PreparedGraphicsPSO variant            = *this;
        variant._stages._desc._arrRTVFormat[0] = format;
        return variant;
    }
} // namespace sw
