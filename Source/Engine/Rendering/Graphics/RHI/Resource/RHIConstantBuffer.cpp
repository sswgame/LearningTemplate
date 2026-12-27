#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIConstantBuffer.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    bool RHIConstantBuffer::create( IRHIDevice* pDevice, uint32 byteSize )
    {
        const bool bInvalidSlotCreation = pDevice == nullptr || byteSize == 0;
        if ( bInvalidSlotCreation )
            return false;
        if ( _buffer != nullptr )
            return isValid();

        RHIBufferDesc desc{};
        desc._type      = RHIBufferType::Constant;
        desc._sizeBytes = byteSize;
        _buffer         = pDevice->createBuffer( RHIResourceCreateKey{}, desc );
        if ( _buffer == nullptr )
            return false;
        _index = pDevice->registerBindlessBufferSRV( _buffer );
        // 뷰를 못 만들면 버퍼도 놓는다. 반쪽 칸을 남기면 다음 `create` 가 `_buffer` 를 보고 다시 만들지 않는다.
        if ( isValid() == false )
            release( pDevice );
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
        if ( pDevice == nullptr )
        {
            clear();
            return;
        }

        // 인덱스를 먼저 놓는다. 버퍼를 먼저 지우면 레지스트리에 죽은 핸들을 가리키는 항목이 남는다.
        if ( _index != kInvalidDescriptorIndex )
            pDevice->unregisterBindlessResource( _index );
        if ( _buffer != nullptr )
            pDevice->releaseHandle( _buffer );
        clear();
    }
} // namespace sw
