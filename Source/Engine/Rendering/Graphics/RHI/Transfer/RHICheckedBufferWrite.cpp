#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHICheckedBufferWrite.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"

namespace sw
{
    namespace
    {
        /** @brief 조각의 목적 구간이 버퍼 안이고 정렬됐는지 봅니다. 아니면 @p pCaller 이름으로 오류를 남깁니다(구간 갱신과 채우기가 같은 조건으로 거절한다). */
        bool validateDestination( const RHIBufferCopyRegion& region, uint32 regionIndex, RHIBufferHandle buffer, uint64 bufferBytes, const utf8* pCaller )
        {
            if ( static_cast<uint64>( region._destinationOffset ) + region._sizeBytes > bufferBytes )
            {
                SW_LOG_ERROR_ID( "RHI.BufferWriteOutside", "%#: region %# [%#, +%#) is outside the %#-byte buffer %#; the whole update is skipped", pCaller, regionIndex, region._destinationOffset, region._sizeBytes,
                                 bufferBytes, buffer.getPacked() );
                return false;
            }
            // 정렬 밖 구간을 앞뒤로 넓히면 GPU 쪽의 이웃 바이트를 덮는다. 엔진의 GPU 데이터는 4 바이트 단위라 여기 닿으면 부르는 쪽의 결함이다.
            if ( region._destinationOffset % kRHIBufferCopyAlignment != 0 || region._sizeBytes % kRHIBufferCopyAlignment != 0 )
            {
                SW_LOG_ERROR_ID( "RHI.BufferRegionUnaligned", "%#: region %# [%#, +%#) of buffer %# is not %#-byte aligned; the whole update is skipped", pCaller, regionIndex, region._destinationOffset,
                                 region._sizeBytes, buffer.getPacked(), kRHIBufferCopyAlignment );
                return false;
            }
            return true;
        }
    } // namespace

    RHICheckedBufferWrite RHICheckedBufferWrite::check( RHIBufferHandle buffer, uint64 writableBytes, uint32 offset, const void* pData, uint32 size, const utf8* pCaller )
    {
        RHICheckedBufferWrite write;
        const bool            bNothingToWrite = buffer == nullptr || size == 0 || writableBytes == 0;
        if ( bNothingToWrite )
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

    void RHICheckedBufferRegions::packRangeTo( uint8* pDestination, uint64 begin, uint64 end ) const
    {
        uint64 regionBegin = 0; // 조각이 모은 바이트에서 시작하는 자리(앞 조각 크기의 합)
        for ( uint32 regionIndex = 0; regionIndex < _regionCount && regionBegin < end; ++regionIndex )
        {
            const uint64 regionEnd = regionBegin + _pRegions[regionIndex]._sizeBytes;
            const uint64 copyBegin = MathUtil::max( begin, regionBegin );
            const uint64 copyEnd   = MathUtil::min( end, regionEnd );
            if ( copyBegin < copyEnd )
                Memory::copy( pDestination + copyBegin, getRegionSource( regionIndex ) + ( copyBegin - regionBegin ), static_cast<size_t>( copyEnd - copyBegin ) );
            regionBegin = regionEnd;
        }
    }

    RHICheckedBufferRegions RHICheckedBufferRegions::check( RHIBufferHandle buffer, uint64 bufferBytes, const void* pBaseSource, uint64 sourceBytes, const RHIBufferCopyRegion* pRegions,
                                                            uint32 regionCount, const utf8* pCaller )
    {
        RHICheckedBufferRegions regions;
        const bool              bNothingToWrite = buffer == nullptr || pRegions == nullptr || regionCount == 0 || bufferBytes == 0;
        if ( bNothingToWrite )
            return regions;
        if ( pBaseSource == nullptr )
        {
            SW_LOG_ERROR_ID( "RHI.BufferWriteSourceMissing", "%#: %# regions for buffer %# without source data; skipped", pCaller, regionCount, buffer.getPacked() );
            return regions;
        }
        uint64 totalBytes = 0;
        for ( uint32 regionIndex = 0; regionIndex < regionCount; ++regionIndex )
        {
            const RHIBufferCopyRegion& region = pRegions[regionIndex];
            if ( validateDestination( region, regionIndex, buffer, bufferBytes, pCaller ) == false )
                return regions;
            if ( static_cast<uint64>( region._sourceOffset ) + region._sizeBytes > sourceBytes )
            {
                SW_LOG_ERROR_ID( "RHI.BufferWriteSourceOutside", "%#: region %# reads [%#, +%#) past the %#-byte source for buffer %#; the whole update is skipped", pCaller, regionIndex,
                                 region._sourceOffset, region._sizeBytes, sourceBytes, buffer.getPacked() );
                return regions;
            }
            totalBytes += region._sizeBytes;
        }
        regions._buffer      = buffer;
        regions._pBaseSource = static_cast<const uint8*>( pBaseSource );
        regions._pRegions    = pRegions;
        regions._totalBytes  = totalBytes;
        regions._regionCount = regionCount;
        return regions;
    }

    RHICheckedBufferRegions RHICheckedBufferRegions::fromFill( const RHICheckedBufferFill& fill, const void* pFilled )
    {
        RHICheckedBufferRegions regions;
        regions._buffer      = fill.getBuffer();
        regions._pBaseSource = static_cast<const uint8*>( pFilled );
        regions._pRegions    = fill.getRegions();
        regions._totalBytes  = fill.getTotalBytes();
        regions._regionCount = fill.getRegionCount();
        return regions;
    }

    RHICheckedBufferFill RHICheckedBufferFill::check( RHIBufferHandle buffer, uint64 bufferBytes, const RHIBufferCopyRegion* pRegions, uint32 regionCount, const RHIBufferFillDelegate& fill,
                                                      const utf8* pCaller )
    {
        RHICheckedBufferFill write;
        const bool           bNothingToWrite = buffer == nullptr || pRegions == nullptr || regionCount == 0 || bufferBytes == 0;
        if ( bNothingToWrite )
            return write;
        if ( fill.isBound() == false )
        {
            SW_LOG_ERROR_ID( "RHI.BufferWriteSourceMissing", "%#: %# regions for buffer %# without a fill body; skipped", pCaller, regionCount, buffer.getPacked() );
            return write;
        }
        uint64 totalBytes = 0;
        for ( uint32 regionIndex = 0; regionIndex < regionCount; ++regionIndex )
        {
            const RHIBufferCopyRegion& region = pRegions[regionIndex];
            if ( validateDestination( region, regionIndex, buffer, bufferBytes, pCaller ) == false )
                return write;
            if ( region._sourceOffset != totalBytes )
            {
                SW_LOG_ERROR_ID( "RHI.BufferFillSourceGap", "%#: 버퍼 %# 의 조각 %# 는 원본 %# 에서 시작하는데 앞 조각들의 끝은 %# 다. 갱신 전체를 건너뛴다", pCaller, buffer.getPacked(), regionIndex,
                                 region._sourceOffset, totalBytes );
                return write;
            }
            totalBytes += region._sizeBytes;
        }
        write._buffer      = buffer;
        write._pFill       = &fill;
        write._pRegions    = pRegions;
        write._totalBytes  = totalBytes;
        write._regionCount = regionCount;
        return write;
    }

    RHICheckedBufferReadback RHICheckedBufferReadback::check( RHIBufferHandle source, uint64 sourceBytes, RHIBufferHandle readback, uint64 readbackBytes, uint32 sizeBytes, const utf8* pCaller )
    {
        RHICheckedBufferReadback copy;
        const bool               bNothingToCopy = source == nullptr || readback == nullptr || sizeBytes == 0 || sourceBytes == 0 || readbackBytes == 0;
        if ( bNothingToCopy )
            return copy;
        if ( source == readback )
        {
            SW_LOG_ERROR_ID( "RHI.CopyBufferToReadbackOutside", "%#: buffer %# is both the source and the readback buffer; skipped", pCaller, source.getPacked() );
            return copy;
        }
        // 복사 크기는 4 의 배수로 올린다(WebGPU copyBufferToBuffer 규칙). 올린 크기도 두 버퍼 안이어야 다섯 백엔드가 같은 바이트를 옮긴다.
        const uint64 copyBytes = MathUtil::align( static_cast<uint64>( sizeBytes ), uint64{ kRHIBufferCopyAlignment } );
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

    RHICheckedBufferCopy RHICheckedBufferCopy::fromReadback( const RHICheckedBufferReadback& readback )
    {
        RHICheckedBufferCopy copy{};
        copy._destination = readback.getReadback();
        copy._source      = readback.getSource();
        copy._sizeBytes   = readback.getCopyBytes();
        return copy;
    }

    RHICheckedBufferCopy RHICheckedBufferCopy::check( RHIBufferHandle destination, uint64 destinationBytes, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceBytes, uint64 sourceOffset,
                                                      uint64 sizeBytes, const utf8* pCaller )
    {
        RHICheckedBufferCopy copy;
        const bool           bNothingToCopy = sizeBytes == 0 || destination == nullptr || source == nullptr || destination == source || sourceBytes == 0 || destinationBytes == 0;
        if ( bNothingToCopy )
            return copy;
        const bool bSourceInside      = sizeBytes <= sourceBytes && sourceOffset <= sourceBytes - sizeBytes;
        const bool bDestinationInside = sizeBytes <= destinationBytes && destinationOffset <= destinationBytes - sizeBytes;
        if ( bSourceInside == false || bDestinationInside == false )
        {
            SW_LOG_ERROR_ID( "RHI.CopyBufferRegionOutside", "%#: %# bytes from %# of a %#-byte buffer to %# of a %#-byte buffer is outside a buffer; skipped", pCaller, sizeBytes, sourceOffset, sourceBytes,
                             destinationOffset, destinationBytes );
            return copy;
        }
        const bool bUnaligned = sourceOffset % kRHIBufferCopyAlignment != 0 || destinationOffset % kRHIBufferCopyAlignment != 0 || sizeBytes % kRHIBufferCopyAlignment != 0;
        if ( bUnaligned )
        {
            SW_LOG_ERROR_ID( "RHI.CopyBufferRegionUnaligned", "%#: offsets and size must be multiples of %# (src %#, dst %#, size %#); skipped", pCaller, kRHIBufferCopyAlignment, sourceOffset,
                             destinationOffset, sizeBytes );
            return copy;
        }
        copy._destination       = destination;
        copy._destinationOffset = destinationOffset;
        copy._source            = source;
        copy._sourceOffset      = sourceOffset;
        copy._sizeBytes         = sizeBytes;
        return copy;
    }

    RHICheckedUAVBarrier RHICheckedUAVBarrier::check( const IRHIDevice* pDevice, RHIBufferHandle buffer, RHIBufferTypeSet allowed, const utf8* pCaller )
    {
        RHICheckedUAVBarrier barrier;
        if ( pDevice != nullptr && pDevice->validateBufferType( buffer, allowed, pCaller ) )
            barrier._buffer = buffer;
        return barrier;
    }

    RHICheckedIndirectArgs RHICheckedIndirectArgs::check( RHIBufferHandle argumentBuffer, uint64 argumentBytes, uint32 argumentOffset, uint32 commandCount, uint32 commandBytes,
                                                          RHIBufferHandle countBuffer, uint64 countBytes, uint32 countOffset, const utf8* pCaller )
    {
        RHICheckedIndirectArgs args;
        const bool             bCounted      = countBuffer != nullptr;
        const bool             bNoArguments  = argumentBuffer == nullptr || commandCount == 0 || argumentBytes == 0;
        const bool             bNoCountBytes = bCounted && countBytes == 0;
        if ( bNoArguments || bNoCountBytes )
            return args;
        const bool bCountUnaligned = bCounted && countOffset % kRHIBufferCopyAlignment != 0;
        if ( argumentOffset % kRHIBufferCopyAlignment != 0 || bCountUnaligned )
        {
            SW_LOG_ERROR_ID( "RHI.IndirectArgsUnaligned", "%#: argument offset %# or count offset %# of buffer %# is not %#-byte aligned; skipped", pCaller, argumentOffset, countOffset,
                             argumentBuffer.getPacked(), kRHIBufferCopyAlignment );
            return args;
        }
        const uint64 argumentEnd   = static_cast<uint64>( argumentOffset ) + static_cast<uint64>( commandCount ) * commandBytes;
        const uint64 countEnd      = static_cast<uint64>( countOffset ) + kCountBytes;
        const bool   bCountOutside = bCounted && countEnd > countBytes;
        if ( argumentEnd > argumentBytes || bCountOutside )
        {
            SW_LOG_ERROR_ID( "RHI.IndirectArgsOutside", "%#: %# commands of %# bytes at %# in a %#-byte argument buffer (count at %# in a %#-byte buffer) are outside a buffer; skipped", pCaller,
                             commandCount, commandBytes, argumentOffset, argumentBytes, countOffset, countBytes );
            return args;
        }
        args._argumentBuffer = argumentBuffer;
        args._argumentOffset = argumentOffset;
        args._commandCount   = commandCount;
        args._countBuffer    = countBuffer;
        args._countOffset    = bCounted ? countOffset : 0u;
        return args;
    }
} // namespace sw
