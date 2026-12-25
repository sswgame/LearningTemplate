/**
 * @file AudioVorbisDecoder.cpp
 * @brief `AudioVorbisDecoder` 입니다. stb_vorbis 구현을 이 TU 하나에만 넣습니다.
 * @note stb_vorbis.c 는 `L`, `C`, `R`, `CHECK`, `TRUE` 같은 짧은 매크로를 남깁니다. 유니티 빌드에서 뒤에 붙는 TU 가 오염되지 않게
 *       include 바로 뒤에서 모두 지웁니다. stb_vorbis 를 다른 파일에서 include 하지 마세요.
 *       주의: `TRUE` 와 `FALSE` 는 stb_vorbis 가 없을 때만 정의합니다. Windows 에서는 `windows.h` 의 정의라서 지우면, 유니티 묶음의 뒤쪽 파일
 *       (d3d11.h 를 처음 include 하는 XAudio2AudioBackend.cpp)이 PCH 없는 빌드에서 깨집니다. 이 TU 가 정의한 경우에만 지웁니다.
 */
#include "pch.h"

#include "Engine/Audio/AudioVorbisDecoder.h"

#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#if !defined( TRUE )
    #define SW_STB_VORBIS_DEFINES_TRUE_FALSE
#endif
#include <stb_vorbis.c>
#undef C
#undef CHECK
#undef CODEBOOK_ELEMENT
#undef CODEBOOK_ELEMENT_BASE
#undef CODEBOOK_ELEMENT_FAST
#undef CODEBOOK_LIMIT
#undef CRC32_POLY
#undef DECODE
#undef DECODE_RAW
#undef DECODE_VQ
#undef EOP
#undef FAST_HUFFMAN_TABLE_MASK
#undef FAST_HUFFMAN_TABLE_SIZE
#undef INVALID_BITS
#undef IS_PUSH_MODE
#undef L
#undef LIBVORBIS_MDCT
#undef LINE_OP
#undef MAX_BLOCKSIZE
#undef MAX_BLOCKSIZE_LOG
#undef NO_CODE
#undef PAGEFLAG_continued_packet
#undef PAGEFLAG_first_page
#undef PAGEFLAG_last_page
#undef PLAYBACK_LEFT
#undef PLAYBACK_MONO
#undef PLAYBACK_RIGHT
#undef R
#undef SAMPLE_unknown
#undef STBV_CDECL
#undef STBV_NOTUSED
#undef USE_MEMORY
#if defined( SW_STB_VORBIS_DEFINES_TRUE_FALSE )
    #undef FALSE
    #undef TRUE
    #undef SW_STB_VORBIS_DEFINES_TRUE_FALSE
#endif
#undef array_size_required
#undef temp_alloc
#undef temp_alloc_restore
#undef temp_alloc_save
#undef temp_block_array
#undef temp_free

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Audio/AudioDownmix.h"
#include "Engine/Audio/AudioPCM.h"
#include "Engine/Audio/AudioStreamSource.h"

namespace sw
{
    namespace
    {
        /**
         * @brief stb_vorbis 에 넘기기 전에, Vorbis 주석 헤더(두 번째 패킷)의 길이 필드들이 패킷 안에 들어오는지 확인합니다.
         * @details stb_vorbis 는 주석 헤더의 공급자 길이, 주석 수, 주석 길이를 패킷 크기와 대조하지 않는다. 1.22 는 값이 커 할당이 실패하면
         *          정리(`vorbis_deinit`)가 아직 채우지 않은 주석 필드까지 `free` 해서 프로세스가 죽었다(CVE-2023-45675, 45676, 45677 계열이며 퍼징이 찾았다).
         *          1.25 는 그 해제를 고쳤지만 큰 길이는 여전히 VORBIS_outofmem 으로 돌아와 아레나를 상한까지 키우게 한다(`OGGOpenUtil::openWithArena`).
         *          서드파티를 고치지 않고 입구에서 막는다. 길이가 패킷 밖을 가리키는 파일은 어차피 망가진 파일이다.
         */
        struct OGGCommentHeaderGuard
        {
            /** @brief 첫 논리 스트림의 @p packetIndex 번째 패킷을 페이지를 건너 모읍니다. 페이지가 잘렸거나 패킷이 끝나지 않으면 false 입니다. */
            [[nodiscard]] static bool collectPacket( const uint8* pBytes, size_t byteCount, uint32 packetIndex, vector<uint8>& outPacketBytes )
            {
                outPacketBytes.clear();
                constexpr size_t kPageHeaderSize = 27;
                size_t           pageOffset      = 0;
                uint32           currentPacket   = 0;
                while ( pageOffset + kPageHeaderSize <= byteCount )
                {
                    if ( Memory::compare( pBytes + pageOffset, "OggS", 4 ) != 0 )
                        return false;
                    const size_t segmentCount = pBytes[pageOffset + 26];
                    if ( pageOffset + kPageHeaderSize + segmentCount > byteCount )
                        return false;
                    const uint8* pSegmentTable = pBytes + pageOffset + kPageHeaderSize;
                    size_t       dataOffset    = pageOffset + kPageHeaderSize + segmentCount;
                    for ( size_t segmentIndex = 0; segmentIndex < segmentCount; ++segmentIndex )
                    {
                        const size_t lacing = pSegmentTable[segmentIndex];
                        if ( dataOffset + lacing > byteCount )
                            return false;
                        if ( currentPacket == packetIndex )
                            outPacketBytes.insert( outPacketBytes.end(), pBytes + dataOffset, pBytes + dataOffset + lacing );
                        dataOffset += lacing;
                        if ( lacing < 255 )
                        {
                            if ( currentPacket == packetIndex )
                                return true;
                            ++currentPacket;
                        }
                    }
                    pageOffset = dataOffset;
                }
                return false;
            }

            /** @brief 주석 헤더의 길이 필드가 모두 패킷 안에 있으면 true 를 반환합니다. */
            static bool isCommentHeaderSane( const uint8* pBytes, size_t byteCount )
            {
                vector<uint8> packetBytes;
                if ( collectPacket( pBytes, byteCount, 1, packetBytes ) == false )
                    return false;
                const size_t size                  = packetBytes.size();
                const bool   bInvalidCommentHeader = size < 7 + 4 + 4 || packetBytes[0] != 3 || Memory::compare( packetBytes.data() + 1, "vorbis", 6 ) != 0;
                if ( bInvalidCommentHeader )
                    return false;
                // 판매자 글(길이 uint32 + 바이트), 주석 수(uint32), 주석 글들 — `ByteReader::readStringView` 와 같은 꼴이다. 주석 하나는 적어도 길이 4 바이트다.
                ByteReader reader( packetBytes.data() + 7, size - 7 );
                (void)reader.readStringView(); // 읽기만 해 길이가 패킷 안인지 본다
                if ( reader.hasFailed() )
                    return false;
                const uint32 commentCount = reader.readUint32();
                if ( reader.canHold( commentCount, sizeof( uint32 ) ) == false )
                    return false;
                for ( uint32 commentIndex = 0; commentIndex < commentCount; ++commentIndex )
                {
                    (void)reader.readStringView();
                    if ( reader.hasFailed() )
                        return false;
                }
                return true;
            }
        };

        /**
         * @brief 디코더 메모리를 우리 버퍼 한 덩어리에서 나눠 주며 stb_vorbis 를 엽니다. 모자라면(VORBIS_outofmem) 두 배로 다시 열고, 상한을 넘으면 실패합니다.
         * @details stb_vorbis 1.22 는 깨진 헤더의 오류 경로에서 `setup_temp_malloc` 으로 잡은 임시 버퍼를 해제하지 않았는데(변이한 Ogg 로 재현됐다), 우리 버퍼 안이면 함께 버려진다.
         *          조작한 헤더가 수백 MB 를 요구하는 경우도 여기서 막힌다. 열린 디코더는 @p inoutListArena 를 닫을 때까지 써서 호출한 쪽이 디코더와 같이 쥐어야 한다.
         */
        struct OGGOpenUtil
        {
            static constexpr size_t kInitialArenaBytes = size_t{ 256 } * 1024;
            static constexpr size_t kMaxArenaBytes     = 64 * constant::memory::kBytesPerMegabyte;

            static stb_vorbis* openWithArena( const uint8* pBytes, size_t byteCount, size_t initialArenaBytes, vector<uint8>& inoutListArena )
            {
                const bool bInvalidOGGBytes = pBytes == nullptr || byteCount < 4 || byteCount > static_cast<size_t>( INT32_MAX ) || Memory::compare( pBytes, "OggS", 4 ) != 0;
                if ( bInvalidOGGBytes )
                    return nullptr;
                if ( OGGCommentHeaderGuard::isCommentHeaderSane( pBytes, byteCount ) == false )
                    return nullptr;
                stb_vorbis* pVorbis = nullptr;
                for ( size_t arenaBytes = MathUtil::max( kInitialArenaBytes, initialArenaBytes ); arenaBytes <= kMaxArenaBytes; arenaBytes *= 2 )
                {
                    inoutListArena.resize( arenaBytes );
                    stb_vorbis_alloc alloc{ reinterpret_cast<utf8*>( inoutListArena.data() ), static_cast<int32>( arenaBytes ) };
                    int32            error = VORBIS__no_error;
                    pVorbis                = stb_vorbis_open_memory( pBytes, static_cast<int32>( byteCount ), &error, &alloc );
                    if ( pVorbis != nullptr || error != VORBIS_outofmem )
                        break;
                }
                return pVorbis;
            }
        };

        /** @brief stb_vorbis 로 OGG 를 앞으로 가며 float 로 푸는 스트리밍 디코더입니다. 채널은 파일 그대로(1 ~ 8, Vorbis 순서)이며 다운믹스는 스트림 창이 합니다. */
        class OGGStreamDecoder final : public IAudioStreamDecoder
        {
        public:
            OGGStreamDecoder( stb_vorbis* pVorbis, vector<uint8>&& listArena, shared_ptr<const vector<uint8>> pKeepAlive, int32 channelCount, uint32 frameCount )
                : _listArena{ std::move( listArena ) }
                , _pKeepAlive{ std::move( pKeepAlive ) }
                , _pVorbis{ pVorbis }
                , _frameCount{ frameCount }
                , _channelCount{ channelCount }
            {
            }

            ~OGGStreamDecoder() override
            {
                if ( _pVorbis != nullptr )
                    stb_vorbis_close( _pVorbis );
            }

            uint32 readFrames( float32* pOut, uint32 frameCount ) override
            {
                const int32 decoded = stb_vorbis_get_samples_float_interleaved( _pVorbis, _channelCount, pOut, static_cast<int32>( frameCount ) * _channelCount );
                return decoded > 0 ? static_cast<uint32>( decoded ) : 0u;
            }

            bool seekToFrame( uint32 frame ) override
            {
                if ( _frameCount < frame )
                    return false;
                if ( frame == 0 )
                    return stb_vorbis_seek_start( _pVorbis ) != 0; // 루프의 되감기는 처음으로 가는 것이 대부분이라 빠른 길을 쓴다
                return stb_vorbis_seek( _pVorbis, frame ) != 0;
            }

        private:
            vector<uint8>                   _listArena;  ///< stb_vorbis 의 메모리입니다. 디코더가 닫힐 때까지 살아 있어야 한다.
            shared_ptr<const vector<uint8>> _pKeepAlive; ///< 압축 바이트입니다(stb_vorbis 가 복사하지 않고 읽는다). 탐색용이면 비어 있다
            stb_vorbis*                     _pVorbis;
            uint32                          _frameCount;
            int32                           _channelCount;
        };
    } // namespace

    unique_ptr<IAudioStreamDecoder> AudioVorbisDecoder::openStream( const uint8* pBytes, size_t byteCount, AudioStreamInfo& outInfo, shared_ptr<const vector<uint8>> pKeepAlive )
    {
        vector<uint8> listArena;
        stb_vorbis*   pVorbis = OGGOpenUtil::openWithArena( pBytes, byteCount, outInfo._decoderArenaBytes, listArena );
        if ( pVorbis == nullptr )
            return nullptr;
        outInfo._decoderArenaBytes                     = listArena.size();
        const stb_vorbis_info info                     = stb_vorbis_get_info( pVorbis );
        const uint32          frameCount               = stb_vorbis_stream_length_in_samples( pVorbis );
        const bool            bUnsupportedVorbisStream = info.channels < 1 || static_cast<int32>( AudioDownmix::kMaxSourceChannelCount ) < info.channels || info.sample_rate == 0 || frameCount == 0;
        if ( bUnsupportedVorbisStream )
        {
            stb_vorbis_close( pVorbis );
            return nullptr;
        }
        outInfo._sampleRate   = info.sample_rate;
        outInfo._frameCount   = frameCount;
        outInfo._channelCount = static_cast<uint16>( info.channels );
        return sw::make_unique<OGGStreamDecoder>( pVorbis, std::move( listArena ), std::move( pKeepAlive ), info.channels, frameCount );
    }

    bool AudioVorbisDecoder::decode( const uint8* pBytes, size_t byteCount, AudioPCM& outPCM )
    {
        // 디코더 메모리는 우리 버퍼 한 덩어리에서 나눠 준다(`OGGOpenUtil::openWithArena`).
        vector<uint8> listArena;
        stb_vorbis*   pVorbis = OGGOpenUtil::openWithArena( pBytes, byteCount, 0, listArena ); // 한 번에 다 푸는 길은 기억해 둔 아레나 크기가 없다
        if ( pVorbis == nullptr )
            return false;

        const stb_vorbis_info info = stb_vorbis_get_info( pVorbis );
        if ( info.channels <= 0 || info.sample_rate == 0 )
        {
            stb_vorbis_close( pVorbis );
            return false;
        }

        // stb_vorbis_decode_memory 와 같은 경로다. 채널을 섞어 16 비트 정수로 끝까지 읽는다.
        constexpr int32 kChunkFrames = 4096;
        vector<int16>   listSample;
        vector<int16>   listChunk( static_cast<size_t>( kChunkFrames ) * static_cast<size_t>( info.channels ) );
        for ( ;; )
        {
            const int32 frameCount = stb_vorbis_get_samples_short_interleaved( pVorbis, info.channels, listChunk.data(), static_cast<int32>( listChunk.size() ) );
            if ( frameCount <= 0 )
                break;
            const size_t chunkSampleCount = static_cast<size_t>( frameCount ) * static_cast<size_t>( info.channels );
            if ( AudioPCM::kDecodeLimits.allowsAppendedBytes( listSample.size() * sizeof( int16 ), chunkSampleCount * sizeof( int16 ) ) == false )
            {
                stb_vorbis_close( pVorbis );
                return false;
            }
            listSample.insert( listSample.end(), listChunk.begin(), listChunk.begin() + static_cast<ptrdiff_t>( frameCount ) * info.channels );
        }
        stb_vorbis_close( pVorbis );
        if ( listSample.empty() )
            return false;

        // PCM 의 약속은 WAV 채널 순서(마스크 비트 오름차순)다. Vorbis 순서(L C R …)의 3 채널 이상은 그 순서로 옮기고 마스크를 적는다.
        uint32 channelMask = 0;
        if ( info.channels > 2 )
        {
            const uint32 channelCount = static_cast<uint32>( info.channels );
            uint32       arrSpeakerBit[AudioDownmix::kMaxSourceChannelCount]{};
            if ( AudioDownmix::getVorbisSpeakers( channelCount, arrSpeakerBit ) == false )
                return false;
            uint32 arrSourceOfTarget[AudioDownmix::kMaxSourceChannelCount]{};
            for ( uint32 targetIndex = 0; targetIndex < channelCount; ++targetIndex )
            {
                // 아직 고르지 않은 가장 낮은 비트의 소스 채널이 다음 목표 채널이다.
                uint32 lowestSource = channelCount;
                for ( uint32 sourceIndex = 0; sourceIndex < channelCount; ++sourceIndex )
                {
                    const bool bTaken = ( channelMask & arrSpeakerBit[sourceIndex] ) != 0;
                    const bool bLower = lowestSource == channelCount || arrSpeakerBit[sourceIndex] < arrSpeakerBit[lowestSource];
                    if ( bTaken == false && bLower )
                        lowestSource = sourceIndex;
                }
                arrSourceOfTarget[targetIndex] = lowestSource;
                channelMask |= arrSpeakerBit[lowestSource];
            }
            int16 arrFrame[AudioDownmix::kMaxSourceChannelCount]{};
            for ( size_t frameStart = 0; frameStart + channelCount <= listSample.size(); frameStart += channelCount )
            {
                for ( uint32 targetIndex = 0; targetIndex < channelCount; ++targetIndex )
                {
                    arrFrame[targetIndex] = listSample[frameStart + arrSourceOfTarget[targetIndex]];
                }
                for ( uint32 targetIndex = 0; targetIndex < channelCount; ++targetIndex )
                {
                    listSample[frameStart + targetIndex] = arrFrame[targetIndex];
                }
            }
        }

        AudioPCM pcm;
        pcm._channelMask    = channelMask;
        pcm._channelCount   = static_cast<uint16>( info.channels );
        pcm._sampleRate     = info.sample_rate;
        pcm._bitsPerSample  = 16;
        const uint8* pBegin = reinterpret_cast<const uint8*>( listSample.data() );
        pcm._listData.assign( pBegin, pBegin + listSample.size() * sizeof( int16 ) );
        outPCM = std::move( pcm );
        return true;
    }
} // namespace sw
