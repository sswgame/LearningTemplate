#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"

namespace sw
{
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
