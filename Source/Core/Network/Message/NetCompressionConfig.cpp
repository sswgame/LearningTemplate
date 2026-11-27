#include "pch.h"

#include "Core/Network/Message/NetCompressionConfig.h"

#include "Core/Compression/CompressionCodecRegistrySubsystem.h"
#include "Core/Serialization/VarIntUtil.h"

namespace sw
{
    namespace
    {
        struct NetCompressionInternal
        {
            static CompressionCodecRegistrySubsystem* resolveRegistry( CompressionCodecRegistrySubsystem* pRegistry )
            {
                return pRegistry != nullptr ? pRegistry : CompressionCodecRegistrySubsystem::getActive();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool NetCompressionConfig::compressEnvelope( const NetCompressionConfig& settings, const uint8* pData, int32 size, SecretBuffer& outBytes,
                                                 CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.wipe();
        const bool bCompressionSkipped = settings._codec == CompressionCodecKind::None || size < settings._minInputBytes || size <= 0;
        if ( bCompressionSkipped )
            return false;
        CompressionCodecRegistrySubsystem* pResolved = NetCompressionInternal::resolveRegistry( pRegistry );
        ICompressionCodec*                 pCodec    = pResolved != nullptr ? pResolved->getCodec( settings._codec ) : nullptr;
        if ( pCodec == nullptr )
            return false;
        vector<uint8> listHeader; // 코덱 표식 · 원래 크기 — 비밀이 아니다
        listHeader.push_back( static_cast<uint8>( settings._codec ) );
        const size_t headerSize = 1 + VarIntUtil::encodeVarUint64( static_cast<uint64>( size ), listHeader );
        uint8* const pOut       = outBytes.resetForWrite( static_cast<size_t>( kMaxEnvelopeHeaderSize ) + pCodec->compressBound( static_cast<size_t>( size ) ) );
        Memory::copy( pOut, listHeader.data(), headerSize );
        size_t compressedSize = 0;
        if ( pCodec->compress( pData, static_cast<size_t>( size ), pOut + headerSize, outBytes.size() - headerSize, compressedSize, settings._level ) == false ||
             static_cast<int64>( compressedSize + headerSize ) >= static_cast<int64>( size ) )
        {
            outBytes.wipe();
            return false; // 줄지 않았다 — 원문을 보낸다
        }
        outBytes.truncate( headerSize + compressedSize );
        return true;
    }

    bool NetCompressionConfig::decompressEnvelope( const uint8* pData, int32 size, int32 maxRawSize, SecretBuffer& outBytes, CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.wipe();
        if ( pData == nullptr || size < 2 )
            return false;
        size_t      sizeEnd                  = 1;
        uint64      rawSize64                = 0;
        uint32      rawSize                  = 0;
        const bool  bReadSize                = VarIntUtil::decodeVarUint64( pData, static_cast<size_t>( size ), sizeEnd, rawSize64 ) && VarIntUtil::narrowToUint32( rawSize64, rawSize );
        const int32 sizeBytes                = static_cast<int32>( sizeEnd ) - 1;
        const bool  bInvalidCompressedHeader = bReadSize == false || rawSize == 0 || rawSize > static_cast<uint32>( maxRawSize );
        if ( bInvalidCompressedHeader )
            return false; // 폭탄 · 깨진 크기 — 코덱을 부르기 전에 끊는다
        if ( pData[0] == static_cast<uint8>( CompressionCodecKind::None ) )
            return false;
        CompressionCodecRegistrySubsystem* pResolved = NetCompressionInternal::resolveRegistry( pRegistry );
        ICompressionCodec*                 pCodec    = pResolved != nullptr ? pResolved->getCodec( static_cast<CompressionCodecKind>( pData[0] ) ) : nullptr;
        if ( pCodec == nullptr )
            return false;
        if ( rawSize > pCodec->decompressBound( static_cast<size_t>( size - 1 - sizeBytes ) ) )
            return false; // 압축 바이트로는 나올 수 없는 원본 크기 — resize 전에 끊는다(B-5)
        uint8* const pOut       = outBytes.resetForWrite( rawSize );
        size_t       written    = 0;
        const int32  headerSize = 1 + sizeBytes;
        if ( pCodec->decompress( pData + headerSize, static_cast<size_t>( size - headerSize ), pOut, outBytes.size(), written ) == false || written != rawSize )
        {
            outBytes.wipe();
            return false;
        }
        return true;
    }
} // namespace sw
