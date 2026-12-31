#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    namespace
    {
        /** @brief 앞 버퍼를 놓고 @p type 로 다시 만듭니다. 네 만들기 함수의 같은 몸통입니다. */
        bool recreateGeometryBuffer( RHIGeometryBuffer& slot, const RHIResourceCreateKey& key, IRHIDevice& device, RHIBufferType type, const void* pData, uint32 sizeBytes )
        {
            RHIBufferDesc desc{};
            desc._type         = type;
            desc._sizeBytes    = sizeBytes;
            desc._pInitialData = pData;
            return RHIOwnerUtil::recreate( slot, slot._buffer, device, [&]
            { return device.createBuffer( key, desc ); } );
        }
    } // namespace

    bool RHIGeometryBuffer::createVertex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        return recreateGeometryBuffer( *this, RHIResourceCreateKey{}, device, RHIBufferType::Vertex, pData, sizeBytes );
    }

    bool RHIGeometryBuffer::createGPUVertex( IRHIDevice& device, uint32 sizeBytes )
    {
        return recreateGeometryBuffer( *this, RHIResourceCreateKey{}, device, RHIBufferType::GPUVertex, nullptr, sizeBytes );
    }

    bool RHIGeometryBuffer::createIndex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        return recreateGeometryBuffer( *this, RHIResourceCreateKey{}, device, RHIBufferType::Index, pData, sizeBytes );
    }

    bool RHIGeometryBuffer::createGPUIndex( IRHIDevice& device, uint32 sizeBytes )
    {
        return recreateGeometryBuffer( *this, RHIResourceCreateKey{}, device, RHIBufferType::GPUIndex, nullptr, sizeBytes );
    }

    void RHIGeometryBuffer::release( IRHIDevice* pDevice )
    {
        RHIOwnerUtil::release( pDevice, _buffer );
    }
} // namespace sw
