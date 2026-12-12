#include "pch.h"

#include "Core/Serialization/VarIntUtil.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Network/Message/StreamMessageEndpoint.h"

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
    bool NetCompressionDesc::compressEnvelope( const NetCompressionDesc& settings, const uint8* pData, int32 size, SecretBuffer& outBytes,
                                               CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.secureZero();
        const bool bCompressionSkipped = settings._codec == CompressionCodecKind::None || size < settings._minInputBytes || size <= 0;
        if ( bCompressionSkipped )
            return false;
        CompressionCodecRegistrySubsystem*  pResolved = NetCompressionInternal::resolveRegistry( pRegistry );
        const shared_ptr<ICompressionCodec> pCodec    = pResolved != nullptr ? pResolved->getCodec( settings._codec ) : nullptr;
        if ( pCodec == nullptr )
            return false;
        vector<uint8> listHeader; // 코덱 표식 · 원래 크기 — 비밀이 아니다
        listHeader.push_back( CompressionCodecKindInfo::toByte( settings._codec ) );
        const size_t headerSize = 1 + VarIntUtil::encodeVarUint64( static_cast<uint64>( size ), listHeader );
        uint8* const pOut       = outBytes.resetForWrite( static_cast<size_t>( kMaxEnvelopeHeaderSize ) + pCodec->compressBound( static_cast<size_t>( size ) ) );
        Memory::copy( pOut, listHeader.data(), headerSize );
        size_t compressedSize = 0;
        if ( pCodec->compress( pData, static_cast<size_t>( size ), pOut + headerSize, outBytes.size() - headerSize, compressedSize, settings._level ) == false ||
             static_cast<int64>( compressedSize + headerSize ) >= static_cast<int64>( size ) )
        {
            outBytes.secureZero();
            return false; // 줄지 않았다 — 원문을 보낸다
        }
        outBytes.truncate( headerSize + compressedSize );
        return true;
    }

    bool NetCompressionDesc::decompressEnvelope( const uint8* pData, int32 size, int32 maxRawSize, int32 maxRatio, SecretBuffer& outBytes, CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.secureZero();
        const bool bHasEnvelope = pData != nullptr && size >= 2;
        if ( bHasEnvelope == false || maxRatio < 1 )
            return false;
        size_t      sizeEnd   = 1;
        uint32      rawSize   = 0;
        const bool  bReadSize = VarIntUtil::decodeVarUint32( pData, static_cast<size_t>( size ), sizeEnd, rawSize );
        const int32 sizeBytes = static_cast<int32>( sizeEnd ) - 1;
        // 몸 상한만 보면 작은 봉투 여럿이 한 청크 안에서 저마다 상한까지 불어난다. 비율은 청크 전체가 낳는 바이트를 묶는다.
        const bool bOverRatio               = static_cast<uint64>( rawSize ) > static_cast<uint64>( size ) * static_cast<uint64>( maxRatio );
        const bool bInvalidCompressedHeader = bReadSize == false || rawSize == 0 || rawSize > static_cast<uint32>( maxRawSize ) || bOverRatio;
        if ( bInvalidCompressedHeader )
            return false; // 폭탄 · 깨진 크기 — 코덱을 부르기 전에 끊는다
        CompressionCodecKind codec = CompressionCodecKind::None;
        if ( CompressionCodecKindInfo::tryFromByte( pData[0], codec ) == false || codec == CompressionCodecKind::None )
            return false;
        CompressionCodecRegistrySubsystem*  pResolved = NetCompressionInternal::resolveRegistry( pRegistry );
        const shared_ptr<ICompressionCodec> pCodec    = pResolved != nullptr ? pResolved->getCodec( codec ) : nullptr;
        if ( pCodec == nullptr )
            return false;
        if ( rawSize > pCodec->decompressBound( static_cast<size_t>( size - 1 - sizeBytes ) ) )
            return false; // 압축 바이트로는 나올 수 없는 원본 크기 — resize 전에 끊는다(B-5)
        uint8* const pOut       = outBytes.resetForWrite( rawSize );
        size_t       written    = 0;
        const int32  headerSize = 1 + sizeBytes;
        if ( pCodec->decompress( pData + headerSize, static_cast<size_t>( size - headerSize ), pOut, outBytes.size(), written ) == false || written != rawSize )
        {
            outBytes.secureZero();
            return false;
        }
        return true;
    }
} // namespace sw
