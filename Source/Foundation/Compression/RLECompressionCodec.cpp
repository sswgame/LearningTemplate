#include "pch.h"

#include "Foundation/Compression/RLECompressionCodec.h"

#include "Core/Memory/Memory.h"

namespace sw
{
    namespace
    {
        constexpr int32 kRLEEmptyBound      = 16;
        constexpr int32 kRLELiteralRunLimit = 128; ///< 리터럴 런 하나가 싣는 바이트 수의 끝 — 그만큼마다 제어 바이트가 하나 든다
        constexpr int32 kRLEBoundSlack      = 64;
        constexpr int32 kRLERunFlag         = 0x80; ///< 제어 바이트의 반복 런 표지
        constexpr int32 kRLERunLengthMask   = 0x7F;

        constexpr size_t kMaxRunLength     = 130;
        constexpr size_t kMaxLiteralLength = 128;
    } // namespace

    CompressionCodecType NullCompressionCodec::getCodecType() const
    {
        return CompressionCodecType::None;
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
        return decompress( pSource, sourceSize, pDestination, destinationCapacity, outCompressedSize ); // 무압축은 양쪽 모두 복사다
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

    CompressionCodecType RLECompressionCodec::getCodecType() const
    {
        return CompressionCodecType::RLE;
    }

    const utf8* RLECompressionCodec::getCodecName() const
    {
        return "RLE";
    }

    size_t RLECompressionCodec::compressBound( size_t uncompressedSize ) const
    {
        if ( uncompressedSize == 0 )
            return kRLEEmptyBound;
        return uncompressedSize + ( uncompressedSize / kRLELiteralRunLimit ) + kRLEBoundSlack;
    }

    size_t RLECompressionCodec::decompressBound( size_t compressedSize ) const
    {
        // 가장 많이 불어나는 것은 반복 런이다. 제어 바이트와 값 두 바이트가 kMaxRunLength 바이트가 된다(리터럴은 1 대 1 보다 작다).
        constexpr size_t kRunRecordBytes = 2;
        return scaleBound( compressedSize / kRunRecordBytes, kMaxRunLength );
    }

    bool RLECompressionCodec::compress( const void* pSource,
                                        size_t      sourceSize,
                                        void*       pDestination,
                                        size_t      destinationCapacity,
                                        size_t&     outCompressedSize,
                                        int32 /*compressionLevel*/ )
    {
        outCompressedSize = 0;
        if ( sourceSize == 0 )
            return true;

        if ( pSource == nullptr || pDestination == nullptr )
            return false;

        const uint8* const pInput  = static_cast<const uint8*>( pSource );
        uint8* const       pOutput = static_cast<uint8*>( pDestination );

        size_t readPosition  = 0;
        size_t writePosition = 0;

        while ( readPosition < sourceSize )
        {
            // 1) 같은 바이트가 이어지는 런을 찾는다
            size_t runLength = 1;
            while ( true )
            {
                const bool bRunContinues = readPosition + runLength < sourceSize && runLength < kMaxRunLength && pInput[readPosition + runLength] == pInput[readPosition];
                if ( bRunContinues == false )
                    break;
                ++runLength;
            }

            if ( runLength >= 3 )
            {
                // 반복 런 기록: MSB = 1, (count - 3) [0..127]
                if ( writePosition + 2 > destinationCapacity )
                    return false;

                pOutput[writePosition++] = static_cast<uint8>( kRLERunFlag | ( runLength - 3 ) );
                pOutput[writePosition++] = pInput[readPosition];
                readPosition += runLength;
            }
            else
            {
                // 2) 리터럴 런(반복되지 않는 바이트 열)을 찾는다
                size_t literalLength = 0;
                while ( readPosition + literalLength < sourceSize && literalLength < kMaxLiteralLength )
                {
                    // 여기서부터 같은 바이트가 3개 이상 이어지면 리터럴을 끊고 반복 런으로 넘긴다
                    const bool bRepeatRunStarts = readPosition + literalLength + 2 < sourceSize &&
                                                  pInput[readPosition + literalLength] == pInput[readPosition + literalLength + 1] &&
                                                  pInput[readPosition + literalLength] == pInput[readPosition + literalLength + 2];
                    if ( bRepeatRunStarts )
                        break;
                    ++literalLength;
                }

                if ( literalLength == 0 )
                    literalLength = 1;

                // 리터럴 런 기록: MSB = 0, (count - 1) [0..127]
                if ( writePosition + 1 + literalLength > destinationCapacity )
                    return false;

                pOutput[writePosition++] = static_cast<uint8>( literalLength - 1 );
                Memory::copy( &pOutput[writePosition], &pInput[readPosition], literalLength );
                writePosition += literalLength;
                readPosition += literalLength;
            }
        }

        outCompressedSize = writePosition;
        return true;
    }

    bool RLECompressionCodec::decompress( const void* pSource,
                                          size_t      sourceSize,
                                          void*       pDestination,
                                          size_t      destinationCapacity,
                                          size_t&     outUncompressedSize )
    {
        outUncompressedSize = 0;
        if ( sourceSize == 0 )
            return true;

        if ( pSource == nullptr || pDestination == nullptr )
            return false;

        const uint8* const pInput  = static_cast<const uint8*>( pSource );
        uint8* const       pOutput = static_cast<uint8*>( pDestination );

        size_t readPosition  = 0;
        size_t writePosition = 0;

        while ( readPosition < sourceSize )
        {
            const uint8 control = pInput[readPosition++];

            if ( ( control & kRLERunFlag ) != 0 )
            {
                // 반복 런
                const size_t runLength = static_cast<size_t>( control & kRLERunLengthMask ) + 3;
                if ( readPosition >= sourceSize )
                    return false;

                const uint8 value = pInput[readPosition++];
                if ( writePosition + runLength > destinationCapacity )
                    return false;

                Memory::set( &pOutput[writePosition], value, runLength );
                writePosition += runLength;
            }
            else
            {
                // 리터럴 런
                const size_t literalLength = static_cast<size_t>( control ) + 1;
                if ( readPosition + literalLength > sourceSize || writePosition + literalLength > destinationCapacity )
                    return false;

                Memory::copy( &pOutput[writePosition], &pInput[readPosition], literalLength );
                readPosition += literalLength;
                writePosition += literalLength;
            }
        }

        outUncompressedSize = writePosition;
        return true;
    }
} // namespace sw
