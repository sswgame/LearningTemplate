#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUSpanPool.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Delegate.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"

namespace sw
{
    GPUFrameFence::GPUFrameFence()
        : _pCompletedValue{ make_shared<atomic<uint64>>( uint64{ 0 } ) }
    {
    }

    uint64 GPUFrameFence::signal( IRHIDevice& device )
    {
        const uint64                     fenceValue      = ++_lastSignalValue;
        const shared_ptr<atomic<uint64>> pCompletedValue = _pCompletedValue;
        // `Abandoned`(못 기다린 비우기)는 완료 값을 올리지 않는다 — 뒤 프레임의 `Completed` 가 그 값을 덮어 올린다(큐 순서).
        device.enqueueFrameCompletion( SW_DELEGATE_LAMBDA( RHIFrameCompletionDelegate, [pCompletedValue, fenceValue]( RHIFrameCompletion result )
        {
            if ( result == RHIFrameCompletion::Completed )
                (void)pCompletedValue->fetch_max( fenceValue, std::memory_order_acq_rel );
        } ) );
        return fenceValue;
    }

    void GPUPendingCopy::record( vector<GPUPendingCopy>& inoutListCopy, IRHICommandList& cmd, RHIBufferState stateAfter )
    {
        for ( size_t index = 0; index < inoutListCopy.size(); )
        {
            const RHIBufferHandle     source       = inoutListCopy[index]._source;
            const RHIBufferHandle     destination  = inoutListCopy[index]._destination;
            const RHIBufferTransition arrBefore[2] = {
                RHIBufferTransition{     source,      RHIBufferState::CopySource},
                RHIBufferTransition{destination, RHIBufferState::CopyDestination}
            };
            cmd.transitionBuffers( arrBefore, 2 );
            for ( ; index < inoutListCopy.size(); ++index )
            {
                const GPUPendingCopy& copy = inoutListCopy[index];
                if ( copy._source != source || copy._destination != destination )
                    break;
                cmd.copyBufferRegion( destination, copy._destinationOffset, source, copy._sourceOffset, copy._sizeBytes );
            }
            const RHIBufferTransition arrAfter[2] = {
                RHIBufferTransition{     source, stateAfter},
                RHIBufferTransition{destination, stateAfter}
            };
            cmd.transitionBuffers( arrAfter, 2 );
        }
        inoutListCopy.clear();
    }

    void GPUPendingCopy::drop( vector<GPUPendingCopy>& inoutListCopy, RHIBufferHandle destination, uint32 base )
    {
        (void)VectorUtil::removeIf( inoutListCopy, [destination, base]( const GPUPendingCopy& copy )
        { return copy._destination == destination && copy._base == base; } );
    }
} // namespace sw
