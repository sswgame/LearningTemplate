#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FrameResourceRegistry.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"

namespace sw
{
    void FrameResourceRegistry::reset()
    {
        _textureArray.fill( RHIBindlessTexture{} );
        _buffers.fill( RegisteredBuffer{} );
        ++_version;
        ++_nonMaterialVersion;
    }

    void FrameResourceRegistry::registerTexture( EngineTextureRole role, RHITextureHandle handle, RHITextureSRVIndex srv )
    {
        // 값이 실제로 달라질 때만 버전을 증가시킨다. 같은 값을 다시 등록하는 것은 상수 버퍼 내용에 영향이 없고,
        // 그때마다 버전을 증가시키면 드로우마다 상수 버퍼를 다시 만들게 된다(배치마다 같은 버퍼를 다시 등록하는 경로가 있다).
        RHIBindlessTexture& entry = _textureArray[role];
        if ( entry._handle == handle && entry._srv == srv )
            return;
        entry = RHIBindlessTexture{ handle, srv };
        ++_version;
        ++_nonMaterialVersion;
    }

    void FrameResourceRegistry::registerBuffer( EngineStructuredBuffer buffer, RHIBufferHandle handle, RHIBufferSRVIndex index )
    {
        RegisteredBuffer& entry = _buffers[buffer];
        if ( entry._handle == handle && entry._index == index )
            return;
        entry = RegisteredBuffer{ handle, index };
        ++_version;
        if ( buffer != EngineStructuredBuffer::Materials )
            ++_nonMaterialVersion;
    }

    void FrameResourceRegistry::registerBuffer( EngineStructuredBuffer buffer, const RHIStructuredBuffer& structuredBuffer )
    {
        registerBuffer( buffer, structuredBuffer._buffer, structuredBuffer._srv );
    }
} // namespace sw
