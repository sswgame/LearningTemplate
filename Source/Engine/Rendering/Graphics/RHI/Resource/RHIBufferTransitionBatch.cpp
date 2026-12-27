#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransitionBatch.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"

namespace sw
{
    void RHIBufferTransitionBatch::add( RHIBufferHandle buffer, RHIBufferState state )
    {
        if ( buffer == nullptr )
            return;
        // 한 단계의 목록은 짧다(컬링 슬롯 수 × 셋) — 선형 탐색이 맵보다 싸다.
        for ( RHIBufferTransition& transition : _pendingList )
        {
            if ( transition._buffer == buffer )
            {
                transition._state = state;
                return;
            }
        }
        _pendingList.push_back( RHIBufferTransition{ buffer, state } );
    }

    void RHIBufferTransitionBatch::flush( IRHICommandList& commands )
    {
        if ( _pendingList.empty() )
            return;
        commands.transitionBuffers( _pendingList.data(), static_cast<uint32>( _pendingList.size() ) );
        _pendingList.clear();
    }
} // namespace sw
