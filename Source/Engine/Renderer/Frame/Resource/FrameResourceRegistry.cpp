#include "pch.h"

#include "Engine/Renderer/Frame/Resource/FrameResourceRegistry.h"

#include "Engine/Graphics/RHI/RHIStructuredBuffer.h"

namespace sw
{
    void FrameResourceRegistry::reset()
    {
        _listTexture.clear();
        _arrBuffer.fill( RegisteredBuffer{} );
        ++_version;
    }

    void FrameResourceRegistry::registerTexture( hashed_string name, RHITextureHandle handle, RHITextureSRVIndex srv )
    {
        // 값이 실제로 달라질 때만 버전을 증가시킨다. 같은 값을 다시 등록하는 것은 상수 버퍼 내용에 영향이 없고,
        // 그때마다 버전을 증가시키면 드로우마다 상수 버퍼를 다시 만들게 된다(배치마다 같은 버퍼를 다시 등록하는 경로가 있다).
        const RHIBindlessTexture texture{ handle, srv };
        for ( TextureEntry& entry : _listTexture )
        {
            if ( entry._name != name )
                continue;
            if ( entry._texture._handle == handle && entry._texture._srv == srv )
                return;
            entry._texture = texture;
            ++_version;
            return;
        }
        _listTexture.push_back( TextureEntry{ name, texture } );
        ++_version;
    }

    void FrameResourceRegistry::registerBuffer( EngineStructuredBuffer buffer, RHIBufferHandle handle, RHIBufferSRVIndex index )
    {
        RegisteredBuffer& entry = _arrBuffer[buffer];
        if ( entry._handle == handle && entry._index == index )
            return;
        entry = RegisteredBuffer{ handle, index };
        ++_version;
    }

    void FrameResourceRegistry::registerBuffer( EngineStructuredBuffer buffer, const RHIStructuredBuffer& structuredBuffer )
    {
        registerBuffer( buffer, structuredBuffer._buffer, structuredBuffer._srv );
    }

    const RHIBindlessTexture* FrameResourceRegistry::findTexture( hashed_string name ) const
    {
        for ( const TextureEntry& entry : _listTexture )
        {
            if ( entry._name == name )
                return &entry._texture;
        }
        return nullptr;
    }
} // namespace sw
