#include "pch.h"

#include "Engine/Graphics/RHI/RHIPipelineState.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    bool RHIPipelineState::createGraphics( IRHIDevice& device, const RHIPipelineStateDesc& desc )
    {
        release( &device );
        _handle = device.createPipelineState( RHIResourceCreateKey{}, desc );
        return isValid();
    }

    bool RHIPipelineState::createGraphics( IRHIDevice& device, const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages )
    {
        release( &device );
        _handle = device.createPipelineState( RHIResourceCreateKey{}, desc, stages );
        return isValid();
    }

    bool RHIPipelineState::createCompute( IRHIDevice& device, string_view shaderPath, string_view entryPoint, const vector<string>& listDefine )
    {
        release( &device );
        _handle = device.createComputePipelineState( RHIResourceCreateKey{}, shaderPath, entryPoint, listDefine );
        return isValid();
    }

    bool RHIPipelineState::createCompute( IRHIDevice& device, const RHICompiledShaderStage& stage, string_view label )
    {
        release( &device );
        _handle = device.createComputePipelineState( RHIResourceCreateKey{}, stage, label );
        return isValid();
    }

    void RHIPipelineState::release( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr && _handle != nullptr )
            pDevice->releaseHandle( _handle );
        _handle = nullptr;
    }
} // namespace sw
