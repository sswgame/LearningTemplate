#include "pch.h"

#include "Engine/Data/Compression/VoiceChatFormat.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include <opus/opus.h>

namespace sw
{
    namespace
    {
        struct VoiceChatFormatInternal
        {
            static constexpr int32   kChannelCount  = 1;
            static constexpr int32   kBitrate       = 24000; ///< 16 kHz 음성의 광대역 비트레이트(bit/s)
            static constexpr float32 kToneAmplitude = 8000.0f;

            /**
             * @brief 엔진 할당기에서 잡은 자리에 상태를 만듭니다. 실패하면 nullptr 과 @p outError 입니다. `Memory::free` 로 풉니다.
             * @details 출처: https://github.com/xiph/opus/blob/v1.6.1/include/opus.h (`opus_encoder_init` — "applications which use their own allocator instead of malloc")
             */
            static OpusEncoder* createEncoder( int& outError )
            {
                OpusEncoder* const pEncoder = static_cast<OpusEncoder*>( Memory::allocate( static_cast<size_t>( opus_encoder_get_size( kChannelCount ) ) ) );
                outError                    = pEncoder != nullptr ? opus_encoder_init( pEncoder, static_cast<opus_int32>( VoiceChatFormat::kSampleRate ), kChannelCount, OPUS_APPLICATION_VOIP ) : OPUS_ALLOC_FAIL;
                if ( outError == OPUS_OK )
                    return pEncoder;
                Memory::free( pEncoder );
                return nullptr;
            }

            /** @brief `createEncoder` 의 디코더 판입니다. */
            static OpusDecoder* createDecoder( int& outError )
            {
                OpusDecoder* const pDecoder = static_cast<OpusDecoder*>( Memory::allocate( static_cast<size_t>( opus_decoder_get_size( kChannelCount ) ) ) );
                outError                    = pDecoder != nullptr ? opus_decoder_init( pDecoder, static_cast<opus_int32>( VoiceChatFormat::kSampleRate ), kChannelCount ) : OPUS_ALLOC_FAIL;
                if ( outError == OPUS_OK )
                    return pDecoder;
                Memory::free( pDecoder );
                return nullptr;
            }
        };
    } // namespace

    VoiceChatEncoder::VoiceChatEncoder()
        : _pEncoder{ nullptr }
    {
        using Internal = VoiceChatFormatInternal;
        int error      = OPUS_OK;
        _pEncoder      = Internal::createEncoder( error );
        if ( _pEncoder == nullptr )
        {
            SW_LOG_ERROR_ID( "VoiceChat.EncoderCreateFailed", "Opus 인코더를 만들지 못했습니다(%#)", opus_strerror( error ) );
            return;
        }
        if ( opus_encoder_ctl( _pEncoder, OPUS_SET_BITRATE( Internal::kBitrate ) ) != OPUS_OK )
            SW_LOG_WARNING_ID( "VoiceChat.BitrateRefused", "Opus 가 비트레이트 %# 를 거절해 기본값으로 인코딩합니다", Internal::kBitrate );
    }

    VoiceChatEncoder::~VoiceChatEncoder()
    {
        Memory::free( _pEncoder );
    }

    bool VoiceChatEncoder::encode( const int16* pFrame, vector<uint8>& outPacket )
    {
        if ( _pEncoder == nullptr || pFrame == nullptr )
            return false;
        outPacket.resize( VoiceChatFormat::kMaxPacketBytes );
        const opus_int32 length = opus_encode( _pEncoder, pFrame, static_cast<int>( VoiceChatFormat::kFrameSamples ), outPacket.data(),
                                               static_cast<opus_int32>( outPacket.size() ) );
        if ( length <= 0 )
        {
            outPacket.clear();
            return false;
        }
        outPacket.resize( static_cast<size_t>( length ) );
        return true;
    }

    void VoiceChatEncoder::reset()
    {
        if ( _pEncoder != nullptr )
            (void)opus_encoder_ctl( _pEncoder, OPUS_RESET_STATE ); // 만든 인코더에는 실패하지 않는 요청이다
    }

    vector<int16> VoiceChatEncoder::makeToneFrame( float32 hertz, uint32 firstSample )
    {
        vector<int16> frame( VoiceChatFormat::kFrameSamples );
        for ( uint32 index = 0; index < VoiceChatFormat::kFrameSamples; ++index )
        {
            const float32 seconds = static_cast<float32>( firstSample + index ) / static_cast<float32>( VoiceChatFormat::kSampleRate );
            const float32 wave    = MathUtil::sin( 2.0f * MathUtil::kPi * hertz * seconds );
            frame[index]          = static_cast<int16>( wave * VoiceChatFormatInternal::kToneAmplitude );
        }
        return frame;
    }

    VoiceChatDecoder::VoiceChatDecoder()
        : _pDecoder{ nullptr }
        , _epoch{ 0 }
        , _sequence{ 0 }
        , _bStarted{ SW_FALSE }
    {
        int error = OPUS_OK;
        _pDecoder = VoiceChatFormatInternal::createDecoder( error );
        if ( _pDecoder == nullptr )
            SW_LOG_ERROR_ID( "VoiceChat.DecoderCreateFailed", "Opus 디코더를 만들지 못했습니다(%#)", opus_strerror( error ) );
    }

    VoiceChatDecoder::~VoiceChatDecoder()
    {
        Memory::free( _pDecoder );
    }

    VoiceChatDecoder::Result VoiceChatDecoder::decode( uint32 epoch, uint32 sequence, const vector<uint8>& packet, vector<int16>& outListSample )
    {
        // 빈 입력은 Opus 가 손실 은닉으로 읽으므로 디코더에 넘기기 전에 거절한다
        const bool bSized = packet.empty() == false && packet.size() <= VoiceChatFormat::kMaxPacketBytes;
        if ( _pDecoder == nullptr || bSized == false )
            return Result::Malformed;
        const bool bSameStream = _bStarted == SW_TRUE && epoch == _epoch;
        if ( bSameStream && sequence <= _sequence )
            return Result::Stale;
        const int32 length = static_cast<int32>( packet.size() );
        const int   count  = opus_packet_get_nb_samples( packet.data(), length, static_cast<opus_int32>( VoiceChatFormat::kSampleRate ) );
        if ( count != static_cast<int>( VoiceChatFormat::kFrameSamples ) )
            return Result::Malformed;

        const uint32 gap = bSameStream ? sequence - _sequence - 1 : 0;
        if ( bSameStream == false || gap > kMaxConcealFrames )
        {
            (void)opus_decoder_ctl( _pDecoder, OPUS_RESET_STATE ); // 만든 디코더에는 실패하지 않는 요청이다
        }
        else
        {
            for ( uint32 frame = 0; frame < gap; ++frame )
            {
                (void)decodeFrame( nullptr, 0, outListSample ); // 은닉을 못 하면 그만큼 짧아질 뿐이다
            }
        }
        if ( decodeFrame( packet.data(), length, outListSample ) == false )
            return Result::Malformed;
        _epoch    = epoch;
        _sequence = sequence;
        _bStarted = SW_TRUE;
        return Result::Decoded;
    }

    bool VoiceChatDecoder::decodeFrame( const uint8* pData, int32 length, vector<int16>& outListSample )
    {
        const size_t start = outListSample.size();
        outListSample.resize( start + VoiceChatFormat::kFrameSamples );
        const int decoded = opus_decode( _pDecoder, pData, length, outListSample.data() + start, static_cast<int>( VoiceChatFormat::kFrameSamples ), 0 );
        if ( decoded != static_cast<int>( VoiceChatFormat::kFrameSamples ) )
        {
            outListSample.resize( start );
            return false;
        }
        return true;
    }
} // namespace sw
