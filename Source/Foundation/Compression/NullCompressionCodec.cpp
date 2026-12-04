#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Foundation/Compression/RLECompressionCodec.h"

namespace sw
{
    CompressionCodecKind NullCompressionCodec::getCodecType() const
    {
        return CompressionCodecKind::None;
    }

    const utf8* NullCompressionCodec::getCodecName() const
    {
        return "Null";
    }

    size_t NullCompressionCodec::compressBound( size_t uncompressedSize ) const
    {
        return uncompressedSize;
    }

    size_t NullCompressionCodec::decompressBound( size_t compressedSize ) const
    {
        return compressedSize;
    }

    bool NullCompressionCodec::compress( const void* pSource,
                                         size_t      sourceSize,
                                         void*       pDestination,
                                         size_t      destinationCapacity,
                                         size_t&     outCompressedSize,
                                         int32 /*compressionLevel*/ )
    {
        outCompressedSize = 0;
        if ( sourceSize == 0 )
            return true;

        const bool bInvalidBuffers = pSource == nullptr || pDestination == nullptr || destinationCapacity < sourceSize;
        if ( bInvalidBuffers )
            return false;

        Memory::copy( pDestination, pSource, sourceSize );
        outCompressedSize = sourceSize;
        return true;
    }

    bool NullCompressionCodec::decompress( const void* pSource,
                                           size_t      sourceSize,
                                           void*       pDestination,
                                           size_t      destinationCapacity,
                                           size_t&     outUncompressedSize )
    {
        outUncompressedSize = 0;
        if ( sourceSize == 0 )
            return true;

        const bool bInvalidBuffers = pSource == nullptr || pDestination == nullptr || destinationCapacity < sourceSize;
        if ( bInvalidBuffers )
            return false;

        Memory::copy( pDestination, pSource, sourceSize );
        outUncompressedSize = sourceSize;
        return true;
    }
} // namespace sw
