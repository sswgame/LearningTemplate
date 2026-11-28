#include "pch.h"

#include "Engine/Graphics/RHI/RHIConstantBuffer.h"

#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/IRHIResourceFactory.h"

namespace sw
{
    bool RHIConstantBuffer::create( IRHIDevice* pDevice, uint32 byteSize )
    {
        const bool bInvalidSlotCreation = pDevice == nullptr || pDevice->getResourceFactory() == nullptr || byteSize == 0;
        if ( bInvalidSlotCreation )
            return false;
        if ( _buffer != nullptr )
            return isValid();

        _buffer = pDevice->getResourceFactory()->createConstantBuffer( RHIResourceCreateKey{}, byteSize );
        if ( _buffer == nullptr )
            return false;
        _index = pDevice->getResourceFactory()->registerBindlessBufferSRV( _buffer );
        return isValid();
    }

    void RHIConstantBuffer::update( IRHIPassCommandList& cmd, const void* pData, uint32 byteSize ) const
    {
        const bool bNothingToUpdate = _buffer == nullptr || pData == nullptr || byteSize == 0;
        if ( bNothingToUpdate )
            return;
        cmd.updateConstantBuffer( _buffer, pData, byteSize );
    }

    void RHIConstantBuffer::release( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr || pDevice->getResourceFactory() == nullptr )
        {
            clear();
            return;
        }

        // 인덱스를 먼저 놓는다. 버퍼를 먼저 지우면 레지스트리에 죽은 핸들을 가리키는 항목이 남는다.
        if ( _index != kInvalidDescriptorIndex )
            pDevice->getResourceFactory()->unregisterBindlessResource( _index );
        if ( _buffer != nullptr )
            pDevice->releaseHandle( _buffer );
        clear();
    }
} // namespace sw
