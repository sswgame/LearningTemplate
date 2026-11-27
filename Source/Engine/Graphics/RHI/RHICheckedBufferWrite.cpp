#include "pch.h"

#include "Engine/Graphics/RHI/RHICheckedBufferWrite.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    RHICheckedBufferWrite RHICheckedBufferWrite::check( RHIBufferHandle buffer, uint64 writableBytes, uint32 offset, const void* pData, uint32 size, const utf8* pCaller )
    {
        RHICheckedBufferWrite write;
        if ( buffer == 0 || size == 0 || writableBytes == 0 )
            return write;
        if ( pData == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.BufferWriteSourceMissing", "%#: %# bytes for buffer %# without source data; skipped", pCaller, size, buffer.getPacked() );
            return write;
        }
        if ( static_cast<uint64>( offset ) + size > writableBytes )
        {
            SW_LOG_ERROR_ID( "RHI.BufferWriteOutside", "%#: %# bytes at %# do not fit the %#-byte writable range of buffer %#; skipped", pCaller, size, offset, writableBytes, buffer.getPacked() );
            return write;
        }
        write._buffer   = buffer;
        write._offset   = offset;
        write._size     = size;
        write._capacity = writableBytes - offset;
        write._pData    = pData;
        return write;
    }

    RHICheckedBufferRegions RHICheckedBufferRegions::check( RHIBufferHandle buffer, uint64 bufferBytes, const void* pBaseSource, const RHIBufferCopyRegion* pRegions, uint32 regionCount,
                                                            const utf8* pCaller )
    {
        RHICheckedBufferRegions regions;
        if ( buffer == 0 || pRegions == nullptr || regionCount == 0 || bufferBytes == 0 )
            return regions;
        if ( pBaseSource == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.BufferWriteSourceMissing", "%#: %# regions for buffer %# without source data; skipped", pCaller, regionCount, buffer.getPacked() );
            return regions;
        }
        for ( uint32 regionIndex = 0; regionIndex < regionCount; ++regionIndex )
        {
            const RHIBufferCopyRegion& region = pRegions[regionIndex];
            if ( static_cast<uint64>( region._dstOffset ) + region._sizeBytes > bufferBytes )
            {
                SW_LOG_ERROR_ID( "RHI.BufferWriteOutside", "%#: region %# [%#, +%#) is outside the %#-byte buffer %#; the whole update is skipped", pCaller, regionIndex, region._dstOffset, region._sizeBytes,
                                 bufferBytes, buffer.getPacked() );
                return regions;
            }
        }
        regions._buffer      = buffer;
        regions._pBaseSource = static_cast<const uint8*>( pBaseSource );
        regions._pRegions    = pRegions;
        regions._regionCount = regionCount;
        return regions;
    }

    RHICheckedBufferReadback RHICheckedBufferReadback::check( RHIBufferHandle source, uint64 sourceBytes, RHIBufferHandle readback, uint64 readbackBytes, uint32 sizeBytes, const utf8* pCaller )
    {
        RHICheckedBufferReadback copy;
        if ( source == 0 || readback == 0 || sizeBytes == 0 || sourceBytes == 0 || readbackBytes == 0 )
            return copy;
        if ( source == readback )
        {
            SW_LOG_ERROR_ID( "RHI.CopyBufferToReadbackOutside", "%#: buffer %# is both the source and the readback buffer; skipped", pCaller, source.getPacked() );
            return copy;
        }
        // 복사 크기는 4 의 배수로 올린다(WebGPU copyBufferToBuffer 규칙). 올린 크기도 두 버퍼 안이어야 다섯 백엔드가 같은 바이트를 옮긴다.
        const uint64 copyBytes = MathUtil::align( static_cast<uint64>( sizeBytes ), uint64{ kCopyAlignment } );
        if ( copyBytes > sourceBytes || copyBytes > readbackBytes )
        {
            SW_LOG_ERROR_ID( "RHI.CopyBufferToReadbackOutside", "%#: %# bytes (copied as %#) do not fit the source (%# bytes) and the readback buffer (%# bytes); skipped", pCaller, sizeBytes, copyBytes,
                             sourceBytes, readbackBytes );
            return copy;
        }
        copy._source    = source;
        copy._readback  = readback;
        copy._copyBytes = static_cast<uint32>( copyBytes ); // 올린 크기도 두 버퍼(uint32 크기 이하)에 든다
        return copy;
    }
} // namespace sw
