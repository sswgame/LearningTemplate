#include "pch.h"

#include "Engine/Audio/Asset/AudioPCM.h"

#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Asset/AudioVorbisDecoder.h"

namespace sw
{
    namespace
    {
        struct AudioPCMInternal
        {
            static constexpr int32 kMinFileSize          = 44; ///< RIFF 머리 + fmt + data 머리
            static constexpr int32 kContainerHeaderSize  = 12;
            static constexpr int32 kPCMFormatSize        = 16; ///< WAVEFORMAT 의 PCM 부분
            static constexpr int32 kBitsPerSampleOffset  = 14;
            static constexpr int32 kExtensibleFormatSize = 40;
            static constexpr int32 kSubFormatTailOffset  = 28;
            static constexpr int32 kExtensionOffset      = 18;
            static constexpr int32 kExtensionSize        = 22;

            static constexpr uint16 kWaveFormatPCM        = 0x0001;
            static constexpr uint16 kWaveFormatIeeeFloat  = 0x0003;
            static constexpr uint16 kWaveFormatExtensible = 0xFFFE;

            /** @brief 확장형 하위 형식 GUID 에서 "PCM, IEEE float" 뒤에 오는 12 바이트입니다(KSDATAFORMAT_SUBTYPE_* 공통 꼬리). */
            static constexpr uint8 kArrSubFormatTail[12] = { 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };
        };
    } // namespace

    bool AudioPCM::parseWAVLayout( const uint8* pBytes, size_t byteCount, AudioPCM& outFormat, size_t& outDataOffset, uint32& outDataSize )
    {
        using Internal = AudioPCMInternal;
        if ( pBytes == nullptr || byteCount < AudioPCMInternal::kMinFileSize )
            return false;
        if ( Memory::compare( pBytes, "RIFF", 4 ) != 0 || Memory::compare( pBytes + 8, "WAVE", 4 ) != 0 )
            return false;

        AudioPCM     pcm;
        size_t       offset = AudioPCMInternal::kContainerHeaderSize;
        const uint8* pData  = nullptr;
        uint32       dataSize{ 0 };
        bool         bHaveFormat{ false };
        uint16       baseFormatTag{ 0 }; ///< PCM 이나 IEEE float 이다. 확장형이면 하위 형식에서 읽는다.

        while ( offset + 8 <= byteCount )
        {
            const uint8* pChunkID  = pBytes + offset;
            const uint32 chunkSize = ByteReader( pBytes + offset + 4, 4 ).readUint32(); // 위 조건이 머리 8 바이트를 맞췄다
            offset += 8;
            if ( chunkSize > byteCount - offset )
                break;

            if ( Memory::compare( pChunkID, "fmt ", 4 ) == 0 && chunkSize >= AudioPCMInternal::kPCMFormatSize )
            {
                // 형식 태그 · 채널 수 · 표본율 · 초당 바이트 · 블록 정렬 · 표본 비트(16 바이트), 확장형이면 그 뒤에 크기 · 유효 비트 · 채널 마스크 · 하위 형식이다.
                const uint8* pFormat = pBytes + offset;
                ByteReader   format( pFormat, chunkSize );
                baseFormatTag      = format.readUint16();
                pcm._channelCount  = format.readUint16();
                pcm._sampleRate    = format.readUint32();
                pcm._bitsPerSample = ByteReader( pFormat + AudioPCMInternal::kBitsPerSampleOffset, chunkSize - AudioPCMInternal::kBitsPerSampleOffset ).readUint16();
                // 확장형이면 유효 비트, 채널 마스크, 하위 형식 GUID 가 뒤에 온다. 하위 형식이 PCM 이나 IEEE float 일 때만 받는다.
                if ( baseFormatTag == Internal::kWaveFormatExtensible )
                {
                    baseFormatTag = 0;
                    if ( chunkSize >= AudioPCMInternal::kExtensibleFormatSize && Memory::compare( pFormat + AudioPCMInternal::kSubFormatTailOffset, Internal::kArrSubFormatTail, sizeof( Internal::kArrSubFormatTail ) ) == 0 )
                    {
                        pcm._bExtensible = SW_TRUE;
                        ByteReader extension( pFormat + AudioPCMInternal::kExtensionOffset, chunkSize - AudioPCMInternal::kExtensionOffset );
                        pcm._validBitsPerSample = extension.readUint16();
                        pcm._channelMask        = extension.readUint32();
                        baseFormatTag           = static_cast<uint16>( extension.readUint32() );
                    }
                }
                bHaveFormat = true;
            }
            else if ( Memory::compare( pChunkID, "data", 4 ) == 0 )
            {
                pData    = pBytes + offset;
                dataSize = chunkSize;
            }
            offset += chunkSize + ( chunkSize & 1u );
        }

        const bool bMissingWaveChunks = bHaveFormat == false || pData == nullptr || dataSize == 0;
        if ( bMissingWaveChunks )
            return false;
        const bool bUnsupportedWaveFormat = ( baseFormatTag != Internal::kWaveFormatPCM && baseFormatTag != Internal::kWaveFormatIeeeFloat ) || pcm._channelCount == 0 || pcm._sampleRate == 0 ||
                                            pcm._bitsPerSample == 0 || ( pcm._bitsPerSample % 8u ) != 0;
        if ( bUnsupportedWaveFormat )
            return false;

        pcm._bFloat   = baseFormatTag == Internal::kWaveFormatIeeeFloat ? SW_TRUE : SW_FALSE;
        outFormat     = std::move( pcm );
        outDataOffset = static_cast<size_t>( pData - pBytes );
        outDataSize   = dataSize;
        return true;
    }

    bool AudioPCM::decodeWAV( const uint8* pBytes, size_t byteCount, AudioPCM& outPCM )
    {
        AudioPCM pcm;
        size_t   dataOffset{ 0 };
        uint32   dataSize{ 0 };
        if ( parseWAVLayout( pBytes, byteCount, pcm, dataOffset, dataSize ) == false )
            return false;
        pcm._listData.assign( pBytes + dataOffset, pBytes + dataOffset + dataSize );
        outPCM = std::move( pcm );
        return true;
    }

    bool AudioPCM::decode( string_view path, const uint8* pBytes, size_t byteCount, AudioPCM& outPCM )
    {
        switch ( AudioClipAssetType::findFileFormat( path ) ) // 코덱은 접미사 칸이 정한다(`AudioClipAssetType::kArrAssetSuffix`)
        {
            case AudioFileFormat::WAV:
                return decodeWAV( pBytes, byteCount, outPCM );
            case AudioFileFormat::Vorbis:
                return AudioVorbisDecoder::decode( pBytes, byteCount, outPCM );
            case AudioFileFormat::Other:
                return false;
        }
        return false;
    }

    void AudioPCM::encodeWAVFloat32( const float32* pInterleaved, uint32 frameCount, uint32 channelCount, uint32 channelMask, uint32 sampleRate, vector<uint8>& outBytes )
    {
        using Internal                  = AudioPCMInternal;
        constexpr uint32 kFormatSize    = 40; // WAVEFORMATEXTENSIBLE
        constexpr uint16 kBitsPerSample = 32;
        const uint32     blockAlign     = channelCount * static_cast<uint32>( sizeof( float32 ) );
        const uint32     dataSize       = frameCount * blockAlign;

        outBytes.clear();
        outBytes.reserve( AudioPCMInternal::kContainerHeaderSize + 8 + kFormatSize + 8 + static_cast<size_t>( dataSize ) );
        outBytes.insert( outBytes.end(), { 'R', 'I', 'F', 'F' } );
        ByteOrderCodec::appendUint32( outBytes, 4 + 8 + kFormatSize + 8 + dataSize );
        outBytes.insert( outBytes.end(), { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' } );
        ByteOrderCodec::appendUint32( outBytes, kFormatSize );
        ByteOrderCodec::appendUint16( outBytes, Internal::kWaveFormatExtensible );
        ByteOrderCodec::appendUint16( outBytes, static_cast<uint16>( channelCount ) );
        ByteOrderCodec::appendUint32( outBytes, sampleRate );
        ByteOrderCodec::appendUint32( outBytes, sampleRate * blockAlign );
        ByteOrderCodec::appendUint16( outBytes, static_cast<uint16>( blockAlign ) );
        ByteOrderCodec::appendUint16( outBytes, kBitsPerSample );
        ByteOrderCodec::appendUint16( outBytes, AudioPCMInternal::kExtensionSize ); // cbSize: 확장 부분의 바이트 수
        ByteOrderCodec::appendUint16( outBytes, kBitsPerSample );
        ByteOrderCodec::appendUint32( outBytes, channelMask );
        // 하위 형식 GUID: 앞 4 바이트가 형식 태그(IEEE float), 뒤 12 바이트는 KSDATAFORMAT_SUBTYPE_* 공통 꼬리다.
        ByteOrderCodec::appendUint32( outBytes, Internal::kWaveFormatIeeeFloat );
        outBytes.insert( outBytes.end(), Internal::kArrSubFormatTail, Internal::kArrSubFormatTail + sizeof( Internal::kArrSubFormatTail ) );
        outBytes.insert( outBytes.end(), { 'd', 'a', 't', 'a' } );
        ByteOrderCodec::appendUint32( outBytes, dataSize );
        const size_t sampleOffset = outBytes.size();
        outBytes.resize( sampleOffset + dataSize );
        if ( dataSize > 0 )
            Memory::copy( outBytes.data() + sampleOffset, pInterleaved, dataSize );
    }
} // namespace sw
