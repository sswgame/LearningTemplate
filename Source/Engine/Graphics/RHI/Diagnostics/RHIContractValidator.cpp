#include "pch.h"

#include "Engine/Graphics/RHI/Diagnostics/RHIContractValidator.h"

#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"

#include "Engine/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"

namespace sw
{
    uint64 RHIContractValidator::ConstantBufferRange::computeHash() const
    {
        return Hash::compute<HashAlgorithm::Local>( _buffer.getPacked(), _offset );
    }

    void RHIContractValidator::beginConstantBufferFrame()
    {
        ScopedLock<mutex> lock{ _constantBufferMutex };
        _setConstantBufferWrites.clear();
    }

    bool RHIContractValidator::recordConstantBufferWriteInternal( RHIBufferHandle buffer, uint32 offset, const RHIDrawDiagnostics& diagnostics )
    {
        if ( buffer == nullptr )
            return true;
        bool bFirstWrite = false;
        {
            ScopedLock<mutex> lock{ _constantBufferMutex };
            bFirstWrite = _setConstantBufferWrites.insert( ConstantBufferRange{ buffer, offset } ).second;
        }
        if ( bFirstWrite == false )
            diagnostics.reportConstantBufferRewrite( buffer, offset );
        return bFirstWrite;
    }

    void RHIContractValidator::recordBufferUploadInternal( RHIBufferHandle buffer, const utf8* pWhat )
    {
        if ( _bufferUploads.isUsedByFrameOnOtherThread( buffer ) )
        {
            reportFatalError( "%# of buffer %# from another thread while the render thread records a frame that uses it - the copy has no order against that frame's reads and transitions. "
                              "Send the update to the render thread",
                              pWhat, buffer.getPacked() );
        }
        _bufferUploads.recordContent( buffer );
    }

    void RHIContractValidator::recordTextureUploadInternal( RHITextureHandle texture, const utf8* pWhat )
    {
        if ( _textureUploads.hasRecordedUse( texture ) )
        {
            reportFatalError( "%# of texture %# after this frame recorded a transition or a render pass of it - the transfer runs before those commands, against a state they have not set. "
                              "Upload before the frame records (FrameRenderer::updateTextureUploads)",
                              pWhat, texture.getPacked() );
        }
        if ( _textureUploads.isUsedByFrameOnOtherThread( texture ) )
        {
            reportFatalError( "%# of texture %# from another thread while the render thread records a frame that can read it - the transfer has no order against that frame. "
                              "Queue the update for the render thread (TextureCache::requestRegionUpdate)",
                              pWhat, texture.getPacked() );
        }
        _textureUploads.recordContent( texture );
    }
} // namespace sw
