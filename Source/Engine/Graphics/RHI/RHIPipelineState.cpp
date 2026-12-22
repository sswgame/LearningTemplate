#include "pch.h"

#include "Engine/Graphics/RHI/RHIPipelineState.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHICompiledGraphicsStages.h"

namespace sw
{
    bool RHIPipelineState::createGraphics( IRHIDevice& device, const RHIPipelineStateDesc& desc )
    {
        return RHIOwnerUtil::recreate( *this, _handle, device, [&]
        {
            RHICompiledGraphicsStages stages;
            return device.compilePipelineStages( desc, stages ) ? device.createPipelineState( RHIResourceCreateKey{}, stages ) : RHIPipelineStateHandle{};
        } );
    }

    bool RHIPipelineState::createGraphics( IRHIDevice& device, const RHICompiledGraphicsStages& stages )
    {
        return RHIOwnerUtil::recreate( *this, _handle, device, [&]
        { return device.createPipelineState( RHIResourceCreateKey{}, stages ); } );
    }

    bool RHIPipelineState::createCompute( IRHIDevice& device, const RHICompiledShaderStage& stage, string_view label )
    {
        return RHIOwnerUtil::recreate( *this, _handle, device, [&]
        { return device.createComputePipelineState( RHIResourceCreateKey{}, stage, label ); } );
    }

    void RHIPipelineState::release( IRHIDevice* pDevice )
    {
        RHIOwnerUtil::release( pDevice, _handle );
    }
} // namespace sw
