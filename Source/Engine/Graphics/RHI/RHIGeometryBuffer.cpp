#include "pch.h"

#include "Engine/Graphics/RHI/RHIGeometryBuffer.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    bool RHIGeometryBuffer::createVertex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        release( &device );
        _buffer = device.createVertexBuffer( RHIResourceCreateKey{}, pData, sizeBytes );
        return isValid();
    }

    bool RHIGeometryBuffer::createGPUVertex( IRHIDevice& device, uint32 sizeBytes )
    {
        release( &device );
        _buffer = device.createGPUVertexBuffer( RHIResourceCreateKey{}, sizeBytes );
        return isValid();
    }

    bool RHIGeometryBuffer::createIndex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        release( &device );
        _buffer = device.createIndexBuffer( RHIResourceCreateKey{}, pData, sizeBytes );
        return isValid();
    }

    void RHIGeometryBuffer::release( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr && _buffer != nullptr )
            pDevice->releaseHandle( _buffer );
        _buffer = nullptr;
    }
} // namespace sw
