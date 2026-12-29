#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIGeometryBindings.h"

#include "Core/Log/LogOnce.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"

namespace sw
{
    void RHIGeometryBindings::setVertexBuffer( uint32 slot, RHIBufferHandle buffer, uint32 stride, uint32 offset )
    {
        if ( slot >= constant::render::kVertexBufferSlotCount )
        {
            SW_LOG_ERROR_ONCE_ID( "RHI.VertexBufferSlotOutOfRange", "setVertexBuffer: slot %# is out of range (%# slots) - ignored", slot, constant::render::kVertexBufferSlotCount );
            return;
        }
        _arrVertexSlot[slot] = RHIBufferBinding{ buffer, stride, offset, 0 };
    }

    void RHIGeometryBindings::setIndexBuffer( RHIBufferHandle buffer, uint32 indexStride, uint32 offset )
    {
        // 다른 폭을 4 로 읽으면 엉뚱한 삼각형을 그린다. 인덱스 버퍼를 비워 다음 인덱스 드로우가 알리고 버려지게 한다(`bindIndexBufferForDraw`).
        if ( indexStride != sizeof( uint16 ) && indexStride != sizeof( uint32 ) )
        {
            SW_LOG_ERROR_ONCE_ID( "RHI.IndexStrideInvalid", "setIndexBuffer: index stride %# is not 2 or 4 - the index buffer is unbound", indexStride );
            _index = makeEmptyIndexBinding();
            return;
        }
        _index = RHIBufferBinding{ buffer, indexStride, offset, 0 };
    }

    void RHIGeometryBindings::clearVertexBuffers()
    {
        for ( RHIBufferBinding& binding : _arrVertexSlot )
        {
            binding = RHIBufferBinding{};
        }
    }

    void RHIGeometryBindings::remove( RHIBufferHandle buffer )
    {
        for ( RHIBufferBinding& binding : _arrVertexSlot )
        {
            if ( binding._buffer == buffer )
                binding = RHIBufferBinding{};
        }
        if ( _index._buffer == buffer )
            _index = makeEmptyIndexBinding();
    }
} // namespace sw
