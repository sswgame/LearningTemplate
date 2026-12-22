#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/PreparedGraphicsPSO.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"

namespace sw
{
    void PreparedGraphicsPSO::prepare( const IRHIDevice& device, const RHIPipelineStateDesc& desc, ShaderBindingLayoutCache& layoutCache )
    {
        _bCompiled = device.compilePipelineStages( desc, _stages );
        _pLayout   = _bCompiled ? &layoutCache.getOrCreate( desc, device.getBackendType() ) : nullptr;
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
} // namespace sw
