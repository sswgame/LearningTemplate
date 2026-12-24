#include "pch.h"

#include "Engine/Data/Compression/VoiceChatFormat.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include <opus/opus.h>

namespace sw
{
    namespace
    {
        struct VoiceChatCodecInternal
        {
            static constexpr int32   kChannelCount  = 1;
            static constexpr int32   kBitrate       = 24000; ///< 16 kHz 음성의 광대역 비트레이트(bit/s)
            static constexpr float32 kToneAmplitude = 8000.0f;
        };
    } // namespace
} // namespace sw

namespace sw
{
    VoiceChatEncoder::VoiceChatEncoder()
        : _pEncoder{ nullptr }
    {
        using Internal = VoiceChatCodecInternal;
        int error      = OPUS_OK;
        _pEncoder      = opus_encoder_create( static_cast<opus_int32>( VoiceChatFormat::kSampleRate ), Internal::kChannelCount, OPUS_APPLICATION_VOIP, &error );
        if ( error != OPUS_OK || _pEncoder == nullptr )
        {
            SW_LOG_ERROR_ID( "VoiceChat.EncoderCreateFailed", "Opus 인코더를 만들지 못했습니다(%#)", opus_strerror( error ) );
            _pEncoder = nullptr;
            return;
        }
        if ( opus_encoder_ctl( _pEncoder, OPUS_SET_BITRATE( Internal::kBitrate ) ) != OPUS_OK )
            SW_LOG_WARNING_ID( "VoiceChat.BitrateRefused", "Opus 가 비트레이트 %# 를 거절해 기본값으로 인코딩합니다", Internal::kBitrate );
    }

    VoiceChatEncoder::~VoiceChatEncoder()
    {
        if ( _pEncoder != nullptr )
            opus_encoder_destroy( _pEncoder );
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
            frame[index]          = static_cast<int16>( wave * VoiceChatCodecInternal::kToneAmplitude );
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
        _pDecoder = opus_decoder_create( static_cast<opus_int32>( VoiceChatFormat::kSampleRate ), VoiceChatCodecInternal::kChannelCount, &error );
        if ( error != OPUS_OK || _pDecoder == nullptr )
        {
            SW_LOG_ERROR_ID( "VoiceChat.DecoderCreateFailed", "Opus 디코더를 만들지 못했습니다(%#)", opus_strerror( error ) );
            _pDecoder = nullptr;
        }
    }

    VoiceChatDecoder::~VoiceChatDecoder()
    {
        if ( _pDecoder != nullptr )
            opus_decoder_destroy( _pDecoder );
    }

    VoiceChatDecoder::Result VoiceChatDecoder::decode( uint32 epoch, uint32 sequence, const vector<uint8>& packet, vector<int16>& outSamples )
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
                (void)decodeFrame( nullptr, 0, outSamples ); // 은닉을 못 하면 그만큼 짧아질 뿐이다
            }
        }
        if ( decodeFrame( packet.data(), length, outSamples ) == false )
            return Result::Malformed;
        _epoch    = epoch;
        _sequence = sequence;
        _bStarted = SW_TRUE;
        return Result::Decoded;
    }

    bool VoiceChatDecoder::decodeFrame( const uint8* pData, int32 length, vector<int16>& outSamples )
    {
        const size_t start = outSamples.size();
        outSamples.resize( start + VoiceChatFormat::kFrameSamples );
        const int decoded = opus_decode( _pDecoder, pData, length, outSamples.data() + start, static_cast<int>( VoiceChatFormat::kFrameSamples ), 0 );
        if ( decoded != static_cast<int>( VoiceChatFormat::kFrameSamples ) )
        {
            outSamples.resize( start );
            return false;
        }
        return true;
    }
} // namespace sw
