#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIContractValidator.h"

#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"

namespace sw
{
    void RHIContractValidator::beginConstantBufferFrame()
    {
        scoped_lock<mutex> lock{ _constantBufferMutex };
        _uniqueConstantBufferWrites.clear();
    }

    bool RHIContractValidator::recordConstantBufferWriteInternal( RHIBufferHandle buffer, uint32 offset, const RHIDrawDiagnostics& diagnostics )
    {
        if ( buffer == nullptr )
            return true;
        bool bFirstWrite = false;
        {
            scoped_lock<mutex> lock{ _constantBufferMutex };
            bFirstWrite = _uniqueConstantBufferWrites.insert( RHIBufferOffsetKey{ buffer, offset } ).second;
        }
        if ( bFirstWrite == false )
            diagnostics.reportConstantBufferRewrite( buffer, offset );
        return bFirstWrite;
    }

    void RHIContractValidator::recordBufferUploadInternal( RHIBufferHandle buffer, const utf8* pWhat )
    {
        if ( _bufferUploads.isUsedByFrameOnOtherThread( buffer ) )
        {
            FatalFormat::reportFatalError( "%# of buffer %# from another thread while the render thread records a frame that uses it - the copy has no order against that frame's reads and transitions. "
                                           "Send the update to the render thread",
                                           pWhat, buffer.getPacked() );
        }
        _bufferUploads.recordContent( buffer );
    }

    void RHIContractValidator::recordTextureUploadInternal( RHITextureHandle texture, const utf8* pWhat )
    {
        if ( _textureUploads.hasRecordedUse( texture ) )
        {
            FatalFormat::reportFatalError( "%# of texture %# after this frame recorded a transition or a render pass of it - the transfer runs before those commands, against a state they have not set. "
                                           "Upload before the frame records (FrameRenderer::updateTextureUploads)",
                                           pWhat, texture.getPacked() );
        }
        if ( _textureUploads.isUsedByFrameOnOtherThread( texture ) )
        {
            FatalFormat::reportFatalError( "%# of texture %# from another thread while the render thread records a frame that can read it - the transfer has no order against that frame. "
                                           "Queue the update for the render thread (TextureCache::requestRegionUpdate)",
                                           pWhat, texture.getPacked() );
        }
        _textureUploads.recordContent( texture );
    }
} // namespace sw
