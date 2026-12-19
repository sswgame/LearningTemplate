#include "pch.h"

#include "Engine/Renderer/Frame/Resource/PreparedGraphicsPSO.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    void PreparedGraphicsPSO::prepare( const IRHIDevice& device, const RHIPipelineStateDesc& desc, ShaderBindingLayoutCache& layoutCache )
    {
        _bCompiled = device.compilePipelineStages( desc, _stages );
        _pLayout   = _bCompiled ? &layoutCache.getOrCreate( desc, device.getBackendType() ) : nullptr;
    }

    RHIPipelineState PreparedGraphicsPSO::create( IRHIDevice& device, const RHIPipelineStateDesc& desc ) const
    {
        RHIPipelineState pso;
        if ( _bCompiled == false )
            return pso;
        SW_PROFILE_SCOPE( "RT.PSO.create" );
        (void)pso.createGraphics( device, desc, _stages ); // 실패는 부르는 쪽이 쓰임과 함께 알린다
        return pso;
    }
} // namespace sw
