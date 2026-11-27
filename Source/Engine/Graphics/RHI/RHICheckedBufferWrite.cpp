#include "pch.h"

#include "Engine/Graphics/RHI/RHICheckedBufferWrite.h"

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
} // namespace sw
