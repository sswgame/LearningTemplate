#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/FramePassContext.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"

namespace sw
{
    void FramePassContext::beginRenderPass( const RHIRenderPassBeginInfo& beginInfo )
    {
        _pCmd->beginRenderPass( beginInfo );
        _boundPSO    = nullptr;
        _lastBindPSO = nullptr;
    }

    void FramePassContext::endRenderPass()
    {
        if ( _pPassDesc != nullptr && _pPassDesc->_bSuspendRenderPass != SW_FALSE )
            _pCmd->suspendRenderPass();
        else
            _pCmd->endRenderPass();
    }

    void FramePassContext::setPipeline( RHIPipelineStateHandle pso )
    {
        _pCmd->setPipelineState( pso );
        if ( _boundPSO == pso )
            return;
        _boundPSO    = pso;
        _lastBindPSO = nullptr;
    }
} // namespace sw
