#include "pch.h"

#include "Game/Framework/Runtime/Base/Network/VoiceCodec.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"

namespace sw
{
    namespace
    {
        struct VoiceCodecInternal
        {
            static constexpr int32   kBias          = 0x84;
            static constexpr int32   kClip          = 32635;
            static constexpr int32   kSignBit       = 0x80;
            static constexpr int32   kTopSegment    = 7;
            static constexpr int32   kTopSegmentBit = 0x4000;
            static constexpr int32   kMantissaMask  = 0x0F;
            static constexpr int32   kMantissaBits  = 4;
            static constexpr int32   kSegmentMask   = 0x70;
            static constexpr int32   kMantissaShift = 3;
            static constexpr float32 kToneAmplitude = 8000.0f;
        };
    } // namespace

    uint8 VoiceCodec::encode( int16 sample )
    {
        using Internal    = VoiceCodecInternal;
        int32       value = sample;
        const int32 sign  = value < 0 ? Internal::kSignBit : 0;
        value             = MathUtil::min( value < 0 ? -value : value, Internal::kClip ) + Internal::kBias;
        int32 segment     = Internal::kTopSegment;
        for ( int32 bit = Internal::kTopSegmentBit; ( value & bit ) == 0 && segment > 0; bit >>= 1 )
        {
            --segment;
        }
        const int32 mantissa = ( value >> ( segment + Internal::kMantissaShift ) ) & Internal::kMantissaMask;
        return static_cast<uint8>( ~( sign | ( segment << Internal::kMantissaBits ) | mantissa ) );
    }

    int16 VoiceCodec::decode( uint8 code )
    {
        using Internal      = VoiceCodecInternal;
        const int32 value   = static_cast<uint8>( ~code );
        const int32 segment = ( value & Internal::kSegmentMask ) >> Internal::kMantissaBits;
        const int32 level   = ( ( ( value & Internal::kMantissaMask ) << Internal::kMantissaShift ) + Internal::kBias ) << segment;
        return static_cast<int16>( ( value & Internal::kSignBit ) != 0 ? Internal::kBias - level : level - Internal::kBias );
    }

    vector<uint8> VoiceCodec::makeToneBlock( float32 hertz )
    {
        vector<uint8> block( SeatSessionMessage::kVoiceBlockSamples );
        for ( uint32 index = 0; index < SeatSessionMessage::kVoiceBlockSamples; ++index )
        {
            const float32 seconds = static_cast<float32>( index ) / static_cast<float32>( SeatSessionMessage::kVoiceSampleRate );
            const float32 wave    = MathUtil::sin( 2.0f * MathUtil::kPi * hertz * seconds );
            block[index]          = encode( static_cast<int16>( wave * VoiceCodecInternal::kToneAmplitude ) );
        }
        return block;
    }
} // namespace sw
