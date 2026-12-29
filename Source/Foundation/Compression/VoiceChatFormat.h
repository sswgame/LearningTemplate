/**
 * @file VoiceChatFormat.h
 * @brief 음성 대화의 Opus 인코더 · 디코더입니다(16 kHz 모노, 20 ms 프레임 하나가 패킷 하나).
 * @details 디코더는 말하는 사람마다 하나이고 받은 패킷의 순서 · 길이를 여기서 검사합니다(언리얼 `IVoiceEncoder` · `IMonoAudioDecoder` 자리).
 *          출처: https://opus-codec.org/docs/opus_api-1.5/group__opus__encoder.html , https://opus-codec.org/docs/opus_api-1.5/group__opus__decoder.html
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

struct OpusEncoder;
struct OpusDecoder;

namespace sw
{
    /** @brief 음성 대화의 표본 형식과 패킷 상한입니다. */
    struct VoiceChatFormat
    {
        static constexpr uint32 kSampleRate     = 16000;
        static constexpr uint32 kFrameSamples   = kSampleRate / 50; ///< 20 ms
        static constexpr uint32 kMaxPacketBytes = 400;              ///< 24 kbps 의 프레임은 60 바이트 남짓이다. 이보다 큰 패킷은 받지 않는다
    };

    /** @brief 말하는 쪽의 인코더입니다. Opus 는 앞 프레임에 기대므로 흐름마다 하나를 씁니다. */
    class SW_API VoiceChatEncoder
    {
    public:
        VoiceChatEncoder();
        ~VoiceChatEncoder();

        VoiceChatEncoder( const VoiceChatEncoder& )            = delete;
        VoiceChatEncoder& operator=( const VoiceChatEncoder& ) = delete;

        /** @brief 표본 `VoiceChatFormat::kFrameSamples` 개를 패킷 하나로 만듭니다. 인코더를 못 열었거나 실패하면 false 입니다. */
        [[nodiscard]] bool encode( const int16* pFrame, vector<uint8>& outPacket );
        /** @brief 흐름을 새로 시작합니다(마이크를 다시 열 때). */
        void reset();

        /** @brief 마이크 없이 소리 길을 확인하는 사인파 프레임 하나입니다. @p firstSample 부터 이어지는 위상입니다. */
        static vector<int16> makeToneFrame( float32 hertz, uint32 firstSample );

    private:
        OpusEncoder* _pEncoder;
    };

    /**
     * @brief 말하는 사람 하나의 디코더입니다. 순번이 낡은 패킷을 버리고, 짧은 빈틈은 손실 은닉으로 메우며, 긴 빈틈과 새 흐름(`epoch`)은 처음부터 풉니다.
     * @details 패킷은 신뢰할 수 없는 입력입니다 — 빈 것 · 상한 초과 · 다른 프레임 길이 · Opus 가 거절하는 것은 `Malformed` 이고 순번을 올리지 않습니다.
     */
    class SW_API VoiceChatDecoder
    {
    public:
        ENUM()
        enum class Result : uint8
        {
            Decoded = 0, ///< 표본을 붙였다
            Stale,       ///< 중복이거나 늦게 온 패킷
            Malformed,   ///< 길이 · 내용이 틀린 패킷
        };

        static constexpr uint32 kMaxConcealFrames = 3; ///< 이보다 긴 빈틈은 메우지 않는다(60 ms)

        VoiceChatDecoder();
        ~VoiceChatDecoder();

        VoiceChatDecoder( const VoiceChatDecoder& )            = delete;
        VoiceChatDecoder& operator=( const VoiceChatDecoder& ) = delete;

        /** @brief 패킷 하나를 풀어 @p outListSample 끝에 붙입니다(은닉한 프레임 포함). */
        [[nodiscard]] Result decode( uint32 epoch, uint32 sequence, const vector<uint8>& packet, vector<int16>& outListSample );

    private:
        [[nodiscard]] bool decodeFrame( const uint8* pData, int32 length, vector<int16>& outListSample );

    private:
        OpusDecoder* _pDecoder;
        uint32       _epoch;
        uint32       _sequence;
        uint8        _bStarted;
    };
} // namespace sw
