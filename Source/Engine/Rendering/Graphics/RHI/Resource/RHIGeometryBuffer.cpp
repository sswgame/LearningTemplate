#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIGeometryBuffer.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    namespace
    {
        struct RHIGeometryBufferInternal
        {
            /** @brief 앞 버퍼를 놓고 @p kind 로 다시 만듭니다. 세 만들기 함수의 같은 몸통입니다. */
            static bool recreate( RHIGeometryBuffer& slot, const RHIResourceCreateKey& key, IRHIDevice& device, RHIBufferKind kind, const void* pData, uint32 sizeBytes )
            {
                RHIBufferDesc desc{};
                desc._kind         = kind;
                desc._sizeBytes    = sizeBytes;
                desc._pInitialData = pData;
                return RHIOwnerUtil::recreate( slot, slot._buffer, device, [&]
                { return device.createBuffer( key, desc ); } );
            }
        };
    } // namespace

    bool RHIGeometryBuffer::createVertex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        return RHIGeometryBufferInternal::recreate( *this, RHIResourceCreateKey{}, device, RHIBufferKind::Vertex, pData, sizeBytes );
    }

    bool RHIGeometryBuffer::createGPUVertex( IRHIDevice& device, uint32 sizeBytes )
    {
        return RHIGeometryBufferInternal::recreate( *this, RHIResourceCreateKey{}, device, RHIBufferKind::GPUVertex, nullptr, sizeBytes );
    }

    bool RHIGeometryBuffer::createIndex( IRHIDevice& device, const void* pData, uint32 sizeBytes )
    {
        return RHIGeometryBufferInternal::recreate( *this, RHIResourceCreateKey{}, device, RHIBufferKind::Index, pData, sizeBytes );
    }

    void RHIGeometryBuffer::release( IRHIDevice* pDevice )
    {
        RHIOwnerUtil::release( pDevice, _buffer );
    }
} // namespace sw
