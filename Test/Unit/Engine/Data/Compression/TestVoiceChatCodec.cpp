// VoiceChatCodecTest — 음성 대화 Opus 코덱: 왕복, 손상 · 길이가 틀린 패킷 거절, 순번(중복 · 역순 · 빈틈 · 새 흐름)(nogpu).
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Data/Compression/VoiceChatFormat.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVoiceChatCodec )

using namespace sw;

namespace
{
    struct VoiceChatCodecTestUtil
    {
        static constexpr float32 kHertz      = 440.0f;
        static constexpr uint32  kFrameCount = 10;

        /** @brief 이어지는 사인파 @p count 프레임의 패킷입니다. */
        static vector<vector<uint8>> makePackets( uint32 count )
        {
            VoiceChatEncoder      encoder;
            vector<vector<uint8>> packets;
            for ( uint32 index = 0; index < count; ++index )
            {
                const vector<int16> frames = VoiceChatEncoder::makeToneFrame( kHertz, index * VoiceChatFormat::kFrameSamples );
                vector<uint8>       packet;
                SW_EXPECT_TRUE( encoder.encode( frames.data(), packet ) );
                packets.push_back( packet );
            }
            return packets;
        }

        /** @brief 표본의 평균 제곱입니다. */
        static float32 computeMeanSquare( const vector<int16>& samples, size_t start )
        {
            float32 sum = 0.0f;
            for ( size_t index = start; index < samples.size(); ++index )
            {
                const float32 sample = static_cast<float32>( samples[index] );
                sum += sample * sample;
            }
            return samples.size() > start ? sum / static_cast<float32>( samples.size() - start ) : 0.0f;
        }
    };
} // namespace

/** @brief [VoiceChatCodecTest] 코덱 상태는 엔진 할당기에서 잡혀 용도 태그에 세이고, 놓으면 모두 돌아온다 */
SW_TEST_CASE( VoiceChatCodecTest, CodecStateCountsUnderTheCallerTag )
{
    if constexpr ( kMemoryTagScopesEnabled )
    {
        const ScopedMemoryTag memoryScope{ MemoryTag::Audio };
        const int64           before = Memory::getThreadLiveBytes( MemoryTag::Audio );
        {
            const VoiceChatEncoder encoder;
            const int64            encoderBytes = Memory::getThreadLiveBytes( MemoryTag::Audio );
            SW_EXPECT_TRUE( encoderBytes > before );
            const VoiceChatDecoder decoder;
            SW_EXPECT_TRUE( Memory::getThreadLiveBytes( MemoryTag::Audio ) > encoderBytes );
        }
        SW_EXPECT_EQUAL( before, Memory::getThreadLiveBytes( MemoryTag::Audio ) );
    }
}

/** @brief [VoiceChatCodecTest] 인코딩한 사인파는 같은 길이로 풀리고 세기가 남는다 */
SW_TEST_CASE( VoiceChatCodecTest, RoundTripKeepsLengthAndEnergy )
{
    using Util                             = VoiceChatCodecTestUtil;
    const vector<vector<uint8>> packets = Util::makePackets( Util::kFrameCount );
    VoiceChatDecoder            decoder;
    vector<int16>               samples;
    for ( uint32 index = 0; index < Util::kFrameCount; ++index )
    {
        SW_EXPECT_TRUE( packets[index].size() <= VoiceChatFormat::kMaxPacketBytes );
        SW_EXPECT_TRUE( decoder.decode( 0, index + 1, packets[index], samples ) == VoiceChatDecoder::Result::Decoded );
    }
    SW_REQUIRE_EQUAL( static_cast<size_t>( Util::kFrameCount * VoiceChatFormat::kFrameSamples ), samples.size() );
    // 손실 압축은 표본이 아니라 세기를 본다(진폭 8000 사인파의 평균 제곱은 3200 만이다). 앞 프레임은 코덱 지연이라 뺀다
    SW_EXPECT_TRUE( Util::computeMeanSquare( samples, samples.size() / 2 ) > 8.0e6f );
}

/** @brief [VoiceChatCodecTest] 빈 것 · 상한 초과 · 20 ms 가 아닌 길이 · 잘린 머리는 거절하고, 바이트를 망가뜨려도 출력은 프레임 단위를 넘지 않는다 */
SW_TEST_CASE( VoiceChatCodecTest, MalformedPacketsAreRejectedOrBounded )
{
    using Util                             = VoiceChatCodecTestUtil;
    const vector<vector<uint8>> packets = Util::makePackets( 2 );
    VoiceChatDecoder            decoder;
    vector<int16>               samples;
    SW_EXPECT_TRUE( decoder.decode( 0, 1, vector<uint8>{}, samples ) == VoiceChatDecoder::Result::Malformed );
    SW_EXPECT_TRUE( decoder.decode( 0, 1, vector<uint8>( VoiceChatFormat::kMaxPacketBytes + 1, uint8{ 0 } ), samples ) == VoiceChatDecoder::Result::Malformed );
    // TOC 0x18 = SILK 협대역 60 ms 한 프레임, 0x03 = 프레임 수 바이트가 있어야 하는 코드 3(RFC 6716 3.1 · 3.2)
    SW_EXPECT_TRUE( decoder.decode( 0, 1, vector<uint8>{ uint8{ 0x18 }, uint8{ 0 } }, samples ) == VoiceChatDecoder::Result::Malformed );
    SW_EXPECT_TRUE( decoder.decode( 0, 1, vector<uint8>{ uint8{ 0x03 } }, samples ) == VoiceChatDecoder::Result::Malformed );
    SW_EXPECT_TRUE( samples.empty() );
    // 거절한 패킷은 순번을 올리지 않는다
    SW_EXPECT_TRUE( decoder.decode( 0, 1, packets[0], samples ) == VoiceChatDecoder::Result::Decoded );

    vector<uint8> damaged = packets[1];
    for ( size_t index = 1; index < damaged.size(); ++index )
    {
        damaged[index] = static_cast<uint8>( damaged[index] ^ 0x5Au );
    }
    samples.clear();
    (void)decoder.decode( 0, 2, damaged, samples ); // 임의 손상은 풀릴 수도 있다
    SW_EXPECT_TRUE( samples.size() <= VoiceChatFormat::kFrameSamples );
}

/** @brief [VoiceChatCodecTest] 중복 · 역순은 버리고, 짧은 빈틈은 메우고, 긴 빈틈은 메우지 않으며, 새 흐름은 순번을 다시 받는다 */
SW_TEST_CASE( VoiceChatCodecTest, SequenceOrderGapsAndNewStreams )
{
    using Util                             = VoiceChatCodecTestUtil;
    const vector<vector<uint8>> packets = Util::makePackets( 1 );
    const size_t                frame      = VoiceChatFormat::kFrameSamples;
    VoiceChatDecoder            decoder;
    vector<int16>               samples;
    SW_EXPECT_TRUE( decoder.decode( 1, 5, packets[0], samples ) == VoiceChatDecoder::Result::Decoded );
    SW_EXPECT_TRUE( decoder.decode( 1, 5, packets[0], samples ) == VoiceChatDecoder::Result::Stale );
    SW_EXPECT_TRUE( decoder.decode( 1, 4, packets[0], samples ) == VoiceChatDecoder::Result::Stale );
    SW_EXPECT_EQUAL( frame, samples.size() );

    samples.clear();
    SW_EXPECT_TRUE( decoder.decode( 1, 8, packets[0], samples ) == VoiceChatDecoder::Result::Decoded );
    SW_EXPECT_EQUAL( frame * 3, samples.size() ); // 6 · 7 은닉 + 8

    samples.clear();
    SW_EXPECT_TRUE( decoder.decode( 1, 100, packets[0], samples ) == VoiceChatDecoder::Result::Decoded );
    SW_EXPECT_EQUAL( frame, samples.size() );

    samples.clear();
    SW_EXPECT_TRUE( decoder.decode( 2, 1, packets[0], samples ) == VoiceChatDecoder::Result::Decoded );
    SW_EXPECT_EQUAL( frame, samples.size() );
}

SW_TEST_FILE_END()
