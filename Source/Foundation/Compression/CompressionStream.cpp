#include "pch.h"

#include "Foundation/Compression/CompressionStream.h"

#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"

namespace sw
{
    namespace
    {
        struct CompressionStreamInternal
        {
            /**
             * @brief 검증한 헤더가 말하는 코덱을 찾고, 그 코덱으로 그 원본 크기가 나올 수 있는지 봅니다. 아니면 nullptr 입니다.
             * @details 헤더의 `_uncompressedSize` 는 그대로 할당 크기가 됩니다. `kMaxUncompressedSize` 만으로는 81 바이트짜리 입력이
             *          620 MB 를 요구해도 통과했고, 그만큼 할당 · 0 채우기 · 비우기를 한 뒤에야 페이로드가 비었다는 것을 알았습니다
             *          (야간 퍼저 `Compression` 대상 10 초 타임아웃). 압축 크기에서 나올 수 있는 최대치는 코덱이 알므로
             *          (`ICompressionCodec::decompressBound`) 할당 전에 그것과 비교합니다. 두 해제 경로가 모두 여기를 지납니다.
             */
            static shared_ptr<ICompressionCodec> findCodecForHeader( const CompressionHeader& header, const CompressionCodecRegistrySubsystem* pRegistry )
            {
                shared_ptr<ICompressionCodec> pCodec = CompressionCodecRegistrySubsystem::findCodec( header._codecType, pRegistry );
                if ( pCodec == nullptr )
                {
                    SW_LOG_ERROR_ID( "Compression.UnsupportedCodec", "Unsupported codec type in stream: %#", static_cast<uint32>( header._codecType ) );
                    return nullptr;
                }

                const uint64 maxUncompressedSize = static_cast<uint64>( pCodec->decompressBound( static_cast<size_t>( header._compressedSize ) ) );
                if ( header._uncompressedSize > maxUncompressedSize )
                {
                    SW_LOG_ERROR_ID( "Compression.SizeExceedsBound", "Stream claims %# bytes from %# compressed bytes, codec %# allows at most %#",
                                     header._uncompressedSize, header._compressedSize, pCodec->getCodecName(), maxUncompressedSize );
                    return nullptr;
                }
                return pCodec;
            }

            /**
             * @brief 검증한 @p header 의 페이로드를 @p codec 으로 @p pDestination 에 풀고 크기 · 체크섬을 봅니다. 두 해제 경로가 헤더 검증 · 코덱 찾기를 한 번씩만 하고 부른다.
             * @param destinationCapacity 원본 크기 이상이어야 합니다(부르는 쪽이 맞췄다).
             */
            static bool decompressPayload( const CompressionHeader& header, ICompressionCodec& codec, const void* pSource, void* pDestination, size_t destinationCapacity,
                                           size_t& outUncompressedSize )
            {
                const uint8* const pSourcePayload    = static_cast<const uint8*>( pSource ) + sizeof( CompressionHeader );
                const size_t       sourcePayloadSize = static_cast<size_t>( header._compressedSize );
                if ( codec.decompress( pSourcePayload, sourcePayloadSize, pDestination, destinationCapacity, outUncompressedSize ) == false )
                {
                    SW_LOG_ERROR_ID( "Compression.DecompressFailed", "Decompression failed using codec: %#", codec.getCodecName() );
                    return false;
                }

                // 헤더가 말한 크기만큼 풀리지 않았으면 실패다. 버퍼가 더 크면 짧게 풀린 채 성공으로 돌아간다.
                if ( outUncompressedSize != static_cast<size_t>( header._uncompressedSize ) )
                {
                    SW_LOG_ERROR_ID( "Compression.SizeMismatch", "Decompressed %# bytes, header says %#", outUncompressedSize, header._uncompressedSize );
                    outUncompressedSize = 0;
                    return false;
                }

                const uint32 calculatedChecksum = CompressionStreamInternal::computeChecksum( pDestination, outUncompressedSize );
                if ( calculatedChecksum != header._checksum )
                {
                    SW_LOG_ERROR_ID( "Compression.ChecksumMismatch", "Checksum mismatch: expected %x, got %x", header._checksum, calculatedChecksum );
                    return false;
                }
                return true;
            }

            /**
             * @brief 버퍼의 FNV-1a 32비트 체크섬을 구합니다.
             */
            static uint32 computeChecksum( const void* pData, size_t dataSize )
            {
                if ( pData == nullptr || dataSize == 0 )
                    return 0;

                const uint8* const pBytes = static_cast<const uint8*>( pData );
                return Hash::compute<HashAlgorithm::FNV1a32>( pBytes, dataSize );
            }
        };
    } // namespace

    bool CompressionStream::verifyHeader( const void* pData, size_t dataSize, CompressionHeader& outHeader )
    {
        if ( pData == nullptr || dataSize < sizeof( CompressionHeader ) )
            return false;

        Memory::copy( &outHeader, pData, sizeof( CompressionHeader ) );
        if ( outHeader._magic != CompressionHeader::kMagic )
            return false;

        if ( outHeader._version != CompressionHeader::kVersion )
            return false;

        // 헤더는 바이트 그대로 복사했다 — 코덱 칸이 열거자 밖 값이면 코덱을 찾기 전에 거절한다.
        CompressionCodecType codec = CompressionCodecType::None;
        if ( CompressionCodecTypeInfo::tryFromByte( CompressionCodecTypeInfo::toByte( outHeader._codecType ), codec ) == false )
            return false;

        // 쓰는 쪽(`compressBuffer`)은 언제나 체크섬을 켠다. 꺼졌거나 모르는 비트가 선 스트림은 이 코드가 쓴 것이 아니다(꺼진 스트림은 무결성 검사 없이 통과했다).
        if ( outHeader._flags != CompressionHeader::kFlagChecksum )
            return false;

        // 덧셈이 아니라 뺄셈으로 비교한다. 덧셈으로 쓰면 스트림에 적힌 크기가 클 때 오버플로가 난다.
        // `_compressedSize` 가 UINT64_MAX 면 `+28` 이 27 로 돌아 검사를 통과하고, 그 뒤 `decompress` 에 sourceSize 로 SIZE_MAX 가
        // 그대로 들어가 코덱이 버퍼 밖을 읽는다. 위에서 `dataSize >= sizeof( CompressionHeader )` 를 이미 확인했으므로 이 뺄셈은 안전하다.
        if ( outHeader._compressedSize > dataSize - sizeof( CompressionHeader ) )
            return false;

        // 해제 후 크기도 여기서 확인한다. 이 값은 그대로 할당 크기가 되므로(vector 오버로드의 resize), 망가진 헤더가 2^60 을
        // 적어 두면 코덱이 한 바이트도 읽기 전에 메모리가 바닥난다.
        if ( outHeader._uncompressedSize > kMaxUncompressedSize )
            return false;

        // 쓰는 쪽(`compressBuffer`)은 빈 원본에 머리를 쓰지 않는다(출력이 빈다). 원본 크기 0 인 머리는 이 코드가 쓴 것이 아니다.
        // 받아 주던 때는 벡터로 푸는 길이 체크섬 · 코덱을 보지 않고 성공했고 고정 버퍼로 푸는 길은 코덱까지 갔다 — 두 길의 답이 달랐다.
        if ( outHeader._uncompressedSize == 0 )
            return false;

        return true;
    }

    bool CompressionStream::compressBuffer( const void*                              pSource,
                                            size_t                                   sourceSize,
                                            vector<uint8>&                           outBytes,
                                            CompressionCodecType                     codecType,
                                            int32                                    compressionLevel,
                                            const CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.clear();
        if ( pSource == nullptr || sourceSize == 0 )
            return true;

        // 읽는 쪽(`verifyHeader`)이 거절할 크기는 쓰지 않는다. 쓰고 나서 읽지 못하는 스트림이 된다.
        if ( static_cast<uint64>( sourceSize ) > kMaxUncompressedSize )
        {
            SW_LOG_ERROR_ID( "Compression.SourceTooLarge", "Source of %# bytes exceeds the stream limit of %# bytes", sourceSize, kMaxUncompressedSize );
            return false;
        }

        // 요청한 코덱이 없으면 다른 코덱으로 바꾸지 않고 실패한다. 부른 쪽은 그 코덱으로 압축됐다고 믿는다.
        const shared_ptr<ICompressionCodec> pCodec = CompressionCodecRegistrySubsystem::findCodec( codecType, pRegistry );
        if ( pCodec == nullptr )
        {
            SW_LOG_ERROR_ID( "Compression.CodecNotRegistered", "Requested codec %# is not registered", CompressionCodecTypeInfo::toByte( codecType ) );
            return false;
        }

        const size_t bound = pCodec->compressBound( sourceSize );
        outBytes.resize( sizeof( CompressionHeader ) + bound );

        CompressionHeader* const pHeader = reinterpret_cast<CompressionHeader*>( outBytes.data() );
        pHeader->_magic                  = CompressionHeader::kMagic;
        pHeader->_version                = CompressionHeader::kVersion;
        pHeader->_codecType              = codecType;
        pHeader->_flags                  = CompressionHeader::kFlagChecksum;
        pHeader->_uncompressedSize       = static_cast<uint64>( sourceSize );
        pHeader->_checksum               = CompressionStreamInternal::computeChecksum( pSource, sourceSize );

        uint8* const pDestinationPayload = outBytes.data() + sizeof( CompressionHeader );
        size_t       compressedSize      = 0;

        const bool bSuccess = pCodec->compress( pSource, sourceSize, pDestinationPayload, bound, compressedSize, compressionLevel );
        if ( bSuccess == false )
        {
            outBytes.clear();
            return false;
        }

        pHeader->_compressedSize = static_cast<uint64>( compressedSize );
        outBytes.resize( sizeof( CompressionHeader ) + compressedSize );
        return true;
    }

    bool CompressionStream::decompressBuffer( const void*                              pSource,
                                              size_t                                   sourceSize,
                                              vector<uint8>&                           outBytes,
                                              const CompressionCodecRegistrySubsystem* pRegistry )
    {
        outBytes.clear();
        if ( pSource == nullptr || sourceSize == 0 )
            return true;

        CompressionHeader header{};
        if ( verifyHeader( pSource, sourceSize, header ) == false )
        {
            SW_LOG_ERROR_ID( "Compression.InvalidHeader", "Invalid compression header (size=%#)", sourceSize );
            return false;
        }

        // 할당 전에 코덱의 상한과 비교한다(아래 resize 가 헤더 값을 그대로 쓴다).
        const shared_ptr<ICompressionCodec> pCodec = CompressionStreamInternal::findCodecForHeader( header, pRegistry );
        if ( pCodec == nullptr )
            return false;

        outBytes.resize( static_cast<size_t>( header._uncompressedSize ) );

        size_t outUncompressedSize = 0;
        if ( CompressionStreamInternal::decompressPayload( header, *pCodec, pSource, outBytes.data(), outBytes.size(), outUncompressedSize ) == false )
        {
            outBytes.clear();
            return false;
        }

        return true;
    }

    bool CompressionStream::decompressBuffer( const void*                              pSource,
                                              size_t                                   sourceSize,
                                              void*                                    pDestination,
                                              size_t                                   destinationCapacity,
                                              size_t&                                  outUncompressedSize,
                                              const CompressionCodecRegistrySubsystem* pRegistry )
    {
        outUncompressedSize = 0;
        if ( pSource == nullptr || sourceSize == 0 )
            return true;

        if ( pDestination == nullptr )
            return false;

        CompressionHeader header{};
        if ( verifyHeader( pSource, sourceSize, header ) == false )
            return false;

        if ( destinationCapacity < static_cast<size_t>( header._uncompressedSize ) )
            return false;

        const shared_ptr<ICompressionCodec> pCodec = CompressionStreamInternal::findCodecForHeader( header, pRegistry );
        if ( pCodec == nullptr )
            return false;
        return CompressionStreamInternal::decompressPayload( header, *pCodec, pSource, pDestination, destinationCapacity, outUncompressedSize );
    }
} // namespace sw
