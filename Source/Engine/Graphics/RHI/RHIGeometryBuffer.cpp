#include "pch.h"

#include "Engine/Graphics/RHI/RHIGeometryBuffer.h"

#include "Engine/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    namespace
    {
        struct RHIGeometryBufferInternal
        {
            static RHIBufferDesc makeDesc( RHIBufferKind kind, const void* pData, uint32 sizeBytes )
            {
                RHIBufferDesc desc{};
                desc._kind         = kind;
                desc._sizeBytes    = sizeBytes;
                desc._pInitialData = pData;
                return desc;
            }
        };
    } // namespace

    bool RHIGeometryBuffer::createVertex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        release( &device );
        _buffer = device.createBuffer( RHIResourceCreateKey{}, RHIGeometryBufferInternal::makeDesc( RHIBufferKind::Vertex, pData, sizeBytes ) );
        return isValid();
    }

    bool RHIGeometryBuffer::createGPUVertex( IRHIDevice& device, uint32 sizeBytes )
    {
        release( &device );
        _buffer = device.createBuffer( RHIResourceCreateKey{}, RHIGeometryBufferInternal::makeDesc( RHIBufferKind::GPUVertex, nullptr, sizeBytes ) );
        return isValid();
    }

    bool RHIGeometryBuffer::createIndex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        release( &device );
        _buffer = device.createBuffer( RHIResourceCreateKey{}, RHIGeometryBufferInternal::makeDesc( RHIBufferKind::Index, pData, sizeBytes ) );
        return isValid();
    }

    void RHIGeometryBuffer::release( IRHIDevice* pDevice )
    {
        if ( pDevice != nullptr && _buffer != nullptr )
            pDevice->releaseHandle( _buffer );
        _buffer = nullptr;
    }
} // namespace sw
