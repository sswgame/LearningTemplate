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

    // NOLINTNEXTLINE(readability-make-member-function-const): 필드는 그대로지만 `_pCmd` 가 가리키는 리스트의 패스를 닫는다 — `beginRenderPass` 와 짝인 기록 동작이라 const 가 아니다.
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
