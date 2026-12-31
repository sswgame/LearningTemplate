#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Audio/Asset/AudioPCM.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Audio/Voice/AudioVoice.h"
#include "Engine/Audio/Voice/AudioVoicePool.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Serialization/ByteWriterTestAccess.h"
#include "Unit/Engine/Audio/Asset/AudioStreamWindowTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAudioVoice )

using namespace sw;

namespace
{
    /** @brief 보이스의 스트림 창을 칸으로 읽습니다(`PROPERTY( NoSave )` 개발 구성 칸). */
    struct AudioVoiceTestAccess
    {
        static constexpr const utf8* kLowPassHzField = "_lowPassHz";
        static constexpr const utf8* kFadeGainField  = "_fadeGain";
        static constexpr const utf8* kIsActive       = "isActive";

        static constexpr const utf8* kStreamField = "_stream";

        static const AudioStreamWindow& getStreamWindow( const AudioVoice& voice ) { return test::ReflectedFieldRead::readReference<AudioStreamWindow>( voice, kStreamField ); }
        static float32                  getLowPassHz( const AudioVoice& self ) { return test::ReflectedFieldRead::read<float32>( self, kLowPassHzField ); }
        static float32                  getFadeGain( const AudioVoice& self ) { return test::ReflectedFieldRead::read<float32>( self, kFadeGainField ); }
        static bool                     isActive( const AudioVoice& self ) { return test::ReflectedMethod<bool()>::call( self, kIsActive ); }
    };

    struct AudioVoiceTestUtil
    {
        static constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

        static shared_ptr<const AudioClipData> makeClip( const vector<float32>& listSample, uint16 channelCount )
        {
            shared_ptr<AudioClipData> pClip = sw::make_shared<AudioClipData>();
            for ( const float32 sample : listSample )
            {
                pClip->_listSample.push_back( AudioPCM::toInt16Sample( sample ) );
            }
            pClip->_frameCount              = static_cast<uint32>( listSample.size() ) / channelCount;
            pClip->_sampleRate              = AudioBlockView::kSampleRate;
            pClip->_channelCount            = channelCount;
            return pClip;
        }

        /** @brief 두 채널이 모두 @p value 인 스테레오 클립입니다. */
        static shared_ptr<const AudioClipData> makeConstantStereo( uint32 frameCount, float32 value )
        {
            return makeClip( vector<float32>( static_cast<size_t>( frameCount ) * 2u, value ), 2 );
        }

        /** @brief 프레임마다 두 채널이 @p listValue 의 값인 스테레오 클립입니다. */
        static shared_ptr<const AudioClipData> makeStereoFrom( const vector<float32>& listValue )
        {
            vector<float32> listSample;
            for ( const float32 value : listValue )
            {
                listSample.push_back( value );
                listSample.push_back( value );
            }
            return makeClip( listSample, 2 );
        }

        static AudioPanDirection makeCenter() { return AudioPanDirection::makeStereoPan( 0.0f ); }

        /** @brief 게인 1 · 가운데로 한 블록(`kBlockFrameCount`)을 섞습니다. 버퍼는 먼저 비웁니다. */
        static void mixCenter( AudioVoice& voice, AudioBlockBuffer& buffer, uint32 frameCount = AudioBlockView::kBlockFrameCount )
        {
            voice.setTarget( 1.0f, makeCenter(), AudioChannelLayout::Stereo );
            buffer.clear( frameCount );
            voice.mix( buffer.makeView( frameCount ) );
        }

        static float32* getLeft( AudioBlockBuffer& buffer ) { return buffer.makeView( AudioBlockView::kBlockFrameCount ).getChannel( 0 ); }
        static float32* getRight( AudioBlockBuffer& buffer ) { return buffer.makeView( AudioBlockView::kBlockFrameCount ).getChannel( 1 ); }

        /** @brief @p listSample(스테레오 교차) 를 스트리밍 클립으로 만듭니다(32 비트 float WAV). 샘플을 메모리 클립과 그대로 맞춰 견줄 수 있습니다. */
        static shared_ptr<const AudioClipData> makeStreamedStereo( const vector<float32>& listSample )
        {
            const uint32  dataBytes = static_cast<uint32>( listSample.size() * sizeof( float32 ) );
            vector<uint8> listByte;
            ByteWriter    writer{ listByte };
            writer.writeBytes( reinterpret_cast<const uint8*>( "RIFF" ), 4 );
            writer.writeUint32( 36u + dataBytes );
            writer.writeBytes( reinterpret_cast<const uint8*>( "WAVE" ), 4 );
            writer.writeBytes( reinterpret_cast<const uint8*>( "fmt " ), 4 );
            writer.writeUint32( 16 );
            ByteWriterTestAccess::writeUint16( writer, 3 );
            ByteWriterTestAccess::writeUint16( writer, 2 );
            writer.writeUint32( AudioBlockView::kSampleRate );
            writer.writeUint32( AudioBlockView::kSampleRate * 8u );
            ByteWriterTestAccess::writeUint16( writer, 8 );
            ByteWriterTestAccess::writeUint16( writer, 32 );
            writer.writeBytes( reinterpret_cast<const uint8*>( "data" ), 4 );
            writer.writeUint32( dataBytes );
            for ( const float32 sample : listSample )
            {
                writer.writeFloat32( sample );
            }

            shared_ptr<AudioClipData> pClip = sw::make_shared<AudioClipData>();
            pClip->_pStream                 = AudioStreamSource::tryCreate( "voice.wav", listByte, Duration::zero() );
            pClip->_frameCount              = static_cast<uint32>( listSample.size() / 2u );
            pClip->_sampleRate              = AudioBlockView::kSampleRate;
            pClip->_channelCount            = 2;
            return pClip;
        }
    };
    using Util = AudioVoiceTestUtil;
} // namespace

/** @brief [AudioVoiceTest] 클립이 없거나 길이가 0 이면 시작하자마자 끝이고 섞어도 아무것도 하지 않는다 */
SW_TEST_CASE( AudioVoiceTest, MissingOrEmptyClipFinishesAtStart )
{
    AudioVoice voice;
    SW_EXPECT_FALSE( AudioVoiceTestAccess::isActive( voice ) );
    SW_EXPECT_FALSE( voice.isFinished() );

    voice.start( shared_ptr<const AudioClipData>{}, LoopMode::Once, 0, true, 0 );
    SW_EXPECT_TRUE( voice.isFinished() );
    SW_EXPECT_FALSE( AudioVoiceTestAccess::isActive( voice ) );

    voice.start( Util::makeClip( vector<float32>{}, 2 ), LoopMode::Loop, 0, true, 0 );
    SW_EXPECT_TRUE( voice.isFinished() );
    SW_EXPECT_FALSE( AudioVoiceTestAccess::isActive( voice ) );
}

/** @brief [AudioVoiceTest] 첫 블록은 0 에서 목표로 램프하고(클릭 없음), 다음 블록은 목표 게인 그대로다 */
SW_TEST_CASE( AudioVoiceTest, RampInStartsFromZero )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, true, 0 );

    Util::mixCenter( voice, buffer );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 1.0f / static_cast<float32>( AudioBlockView::kBlockFrameCount ), pLeft[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.5f, pLeft[AudioBlockView::kBlockFrameCount / 2u - 1u], Util::kTolerance );
    SW_EXPECT_NEAR( 1.0f, pLeft[AudioBlockView::kBlockFrameCount - 1u], Util::kTolerance );

    Util::mixCenter( voice, buffer );
    SW_EXPECT_NEAR( 1.0f, pLeft[0], Util::kTolerance );
    SW_EXPECT_NEAR( 1.0f, pLeft[AudioBlockView::kBlockFrameCount - 1u], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 램프를 끄면 첫 샘플부터 목표 게인이다(박자에 맞춘 시작) */
SW_TEST_CASE( AudioVoiceTest, NoRampAppliesTheTargetFromTheFirstSample )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );
    voice.setTarget( 0.5f, Util::makeCenter(), AudioChannelLayout::Stereo );
    buffer.clear( AudioBlockView::kBlockFrameCount );
    voice.mix( buffer.makeView( AudioBlockView::kBlockFrameCount ) );
    SW_EXPECT_NEAR( 0.5f, Util::getLeft( buffer )[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.5f, Util::getRight( buffer )[0], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 블록 사이의 볼륨 변화는 블록 안에서 선형으로 옮겨 간다 */
SW_TEST_CASE( AudioVoiceTest, VolumeChangeRampsAcrossTheBlock )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );
    Util::mixCenter( voice, buffer );

    voice.setTarget( 0.0f, Util::makeCenter(), AudioChannelLayout::Stereo );
    buffer.clear( AudioBlockView::kBlockFrameCount );
    voice.mix( buffer.makeView( AudioBlockView::kBlockFrameCount ) );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 0.5f, pLeft[AudioBlockView::kBlockFrameCount / 2u - 1u], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[AudioBlockView::kBlockFrameCount - 1u], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 모노 소스의 가운데는 등전력이라 채널마다 -3 dB 다 */
SW_TEST_CASE( AudioVoiceTest, MonoCenterIsEqualPower )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeClip( vector<float32>( 2048, 1.0f ), 1 ), LoopMode::Once, 0, false, 0 );
    Util::mixCenter( voice, buffer );
    SW_EXPECT_NEAR( MathUtil::kInvSqrt2, Util::getLeft( buffer )[0], Util::kTolerance );
    SW_EXPECT_NEAR( MathUtil::kInvSqrt2, Util::getRight( buffer )[0], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 스테레오 소스는 밸런스다 — 한쪽으로 가면 반대쪽만 준다. 범위 밖 팬은 자른다 */
SW_TEST_CASE( AudioVoiceTest, StereoSourceBalance )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );

    voice.setTarget( 1.0f, AudioPanDirection::makeStereoPan( -0.5f ), AudioChannelLayout::Stereo );
    buffer.clear( AudioBlockView::kBlockFrameCount );
    voice.mix( buffer.makeView( AudioBlockView::kBlockFrameCount ) );
    SW_EXPECT_NEAR( 1.0f, Util::getLeft( buffer )[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.5f, Util::getRight( buffer )[0], Util::kTolerance );

    AudioVoice hardRight;
    hardRight.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );
    AudioPanDirection direction = AudioPanDirection::makeStereoPan( 1.0f );
    direction._right            = 5.0f;
    hardRight.setTarget( 1.0f, direction, AudioChannelLayout::Stereo );
    buffer.clear( AudioBlockView::kBlockFrameCount );
    hardRight.mix( buffer.makeView( AudioBlockView::kBlockFrameCount ) );
    SW_EXPECT_NEAR( 0.0f, Util::getLeft( buffer )[0], Util::kTolerance );
    SW_EXPECT_NEAR( 1.0f, Util::getRight( buffer )[0], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 스테레오 소스는 어느 레이아웃에서나 앞 두 채널에만 나간다 */
SW_TEST_CASE( AudioVoiceTest, StereoSourceUsesOnlyTheFrontPairInSurround )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Surround51 );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );
    voice.setTarget( 1.0f, Util::makeCenter(), AudioChannelLayout::Surround51 );
    buffer.clear( AudioBlockView::kBlockFrameCount );
    const AudioBlockView view = buffer.makeView( AudioBlockView::kBlockFrameCount );
    voice.mix( view );
    SW_EXPECT_NEAR( 1.0f, view.getChannel( 0 )[0], Util::kTolerance );
    SW_EXPECT_NEAR( 1.0f, view.getChannel( 1 )[0], Util::kTolerance );
    for ( uint32 channelIndex = 2; channelIndex < view._channelCount; ++channelIndex )
    {
        SW_EXPECT_NEAR( 0.0f, view.getChannel( channelIndex )[0], 0.0f );
    }
}

/** @brief [AudioVoiceTest] 바이노럴이어도 스테레오 소스는 HRTF 를 타지 않고 그대로 나간다 */
SW_TEST_CASE( AudioVoiceTest, BinauralLayoutLeavesStereoSourcesAlone )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Binaural );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 0.5f ), LoopMode::Once, 0, false, 0 );
    AudioPanDirection direction = Util::makeCenter();
    direction._mode             = AudioPanMode::Surround;
    voice.setTarget( 1.0f, direction, AudioChannelLayout::Binaural );
    buffer.clear( AudioBlockView::kBlockFrameCount );
    voice.mix( buffer.makeView( AudioBlockView::kBlockFrameCount ) );
    SW_EXPECT_NEAR( 0.5f, Util::getLeft( buffer )[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.5f, Util::getRight( buffer )[0], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 시작 지연 동안은 소리도 위치 진행도 없고, 블록을 넘는 지연은 다음 블록까지 이어진다 */
SW_TEST_CASE( AudioVoiceTest, StartDelay )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 100, false, 0 );
    Util::mixCenter( voice, buffer );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 0.0f, pLeft[99], 0.0f );
    SW_EXPECT_NEAR( 1.0f, pLeft[100], Util::kTolerance );
    SW_EXPECT_NEAR( 156.0, voice.getPosition(), 0.0 );

    AudioVoice longDelay;
    longDelay.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, AudioBlockView::kBlockFrameCount + 44u, false, 0 );
    Util::mixCenter( longDelay, buffer );
    SW_EXPECT_NEAR( 0.0f, pLeft[AudioBlockView::kBlockFrameCount - 1u], 0.0f );
    SW_EXPECT_NEAR( 0.0, longDelay.getPosition(), 0.0 );
    Util::mixCenter( longDelay, buffer );
    SW_EXPECT_NEAR( 0.0f, pLeft[43], 0.0f );
    SW_EXPECT_NEAR( 1.0f, pLeft[44], Util::kTolerance );
    SW_EXPECT_NEAR( 212.0, longDelay.getPosition(), 0.0 );
}

/** @brief [AudioVoiceTest] 루프가 아니면 끝에서 끝난다 — 뒤 프레임은 더하지 않고, 끝난 보이스는 더 섞이지 않는다 */
SW_TEST_CASE( AudioVoiceTest, NonLoopingVoiceEndsAtTheLastFrame )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 10, 1.0f ), LoopMode::Once, 0, false, 0 );
    SW_EXPECT_TRUE( AudioVoiceTestAccess::isActive( voice ) );
    Util::mixCenter( voice, buffer );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 1.0f, pLeft[9], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[10], 0.0f );
    SW_EXPECT_TRUE( voice.isFinished() );
    SW_EXPECT_FALSE( AudioVoiceTestAccess::isActive( voice ) );

    Util::mixCenter( voice, buffer );
    SW_EXPECT_NEAR( 0.0f, pLeft[0], 0.0f );
    SW_EXPECT_NEAR( 10.0, voice.getPosition(), 0.0 );
}

/** @brief [AudioVoiceTest] 루프는 끝나지 않고 위치를 감으며, 값은 클립을 되풀이한다 */
SW_TEST_CASE( AudioVoiceTest, LoopingVoiceWraps )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeStereoFrom( { 0.0f, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f } ), LoopMode::Loop, 0, false, 0 );
    Util::mixCenter( voice, buffer );
    SW_EXPECT_FALSE( voice.isFinished() );
    SW_EXPECT_NEAR( static_cast<float64>( AudioBlockView::kBlockFrameCount % 10u ), voice.getPosition(), 0.000001 );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 0.3f, pLeft[13], Util::kTolerance );
    SW_EXPECT_NEAR( 0.9f, pLeft[29], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 소수 위치는 선형 보간이고, 끝 프레임의 다음 자리는 루프면 첫 프레임 · 아니면 끝 프레임 그대로다 */
SW_TEST_CASE( AudioVoiceTest, FractionalRateInterpolates )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    const float32* pLeft = Util::getLeft( buffer );

    AudioVoice once;
    once.start( Util::makeStereoFrom( { 0.0f, 0.25f, 0.5f, 0.75f } ), LoopMode::Once, 0, false, 0 );
    once.setPlaybackRate( 0.5 );
    Util::mixCenter( once, buffer );
    SW_EXPECT_NEAR( 0.125f, pLeft[1], Util::kTolerance );
    SW_EXPECT_NEAR( 0.75f, pLeft[6], Util::kTolerance );
    SW_EXPECT_NEAR( 0.75f, pLeft[7], Util::kTolerance ); // 다음 자리가 없어 끝 값을 잡는다
    SW_EXPECT_TRUE( once.isFinished() );

    AudioVoice loop;
    loop.start( Util::makeStereoFrom( { 0.0f, 0.25f, 0.5f, 0.75f } ), LoopMode::Loop, 0, false, 0 );
    loop.setPlaybackRate( 0.5 );
    Util::mixCenter( loop, buffer );
    SW_EXPECT_NEAR( 0.375f, pLeft[7], Util::kTolerance ); // 0.75 와 첫 프레임 0 의 가운데
    SW_EXPECT_NEAR( 0.0f, pLeft[8], Util::kTolerance );

    AudioVoice fast;
    fast.start( Util::makeStereoFrom( { 0.0f, 0.25f, 0.5f, 0.75f } ), LoopMode::Once, 0, false, 0 );
    fast.setPlaybackRate( 2.0 );
    Util::mixCenter( fast, buffer );
    SW_EXPECT_NEAR( 0.5f, pLeft[1], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[2], 0.0f );
    SW_EXPECT_TRUE( fast.isFinished() );
}

/**
 * @brief [AudioVoiceTest] 속도 0 은 자리를 지키고, 음수는 거꾸로 읽는다 — 루프는 처음에서 끝으로 감기고 한 번 소리는 처음을 지나면 끝난다
 * @details 변이: `wrapPosition` 이 음수 자리를 두면 루프 · 끝남 단언이 진다.
 */
SW_TEST_CASE( AudioVoiceTest, NegativeRatePlaysBackwards )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    const float32* pLeft = Util::getLeft( buffer );

    AudioVoice loop;
    loop.start( Util::makeStereoFrom( { 0.0f, 0.25f, 0.5f, 0.75f } ), LoopMode::Loop, 0, false, 0 );
    loop.setPlaybackRate( 0.0 );
    Util::mixCenter( loop, buffer );
    SW_EXPECT_NEAR( 0.0, loop.getPosition(), 0.000001 );
    loop.setPlaybackRate( -1.0 );
    Util::mixCenter( loop, buffer );
    SW_EXPECT_NEAR( 0.0f, pLeft[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.75f, pLeft[1], Util::kTolerance );
    SW_EXPECT_NEAR( 0.5f, pLeft[2], Util::kTolerance );
    SW_EXPECT_FALSE( loop.isFinished() );

    AudioVoice once;
    once.start( Util::makeStereoFrom( { 0.0f, 0.25f, 0.5f, 0.75f } ), LoopMode::Once, 0, false, 0 );
    once.setPosition( 2.0 );
    once.setPlaybackRate( -1.0 );
    Util::mixCenter( once, buffer );
    SW_EXPECT_NEAR( 0.5f, pLeft[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[2], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[3], 0.0f );
    SW_EXPECT_TRUE( once.isFinished() );
}

/** @brief [AudioVoiceTest] 위치 옮기기: 음수는 0 으로, 끝 이상은 루프면 감고 아니면 끝낸다. 클립이 없으면 아무것도 하지 않는다 */
SW_TEST_CASE( AudioVoiceTest, SetPositionBoundaries )
{
    AudioVoice empty;
    empty.setPosition( 5.0 );
    SW_EXPECT_NEAR( 0.0, empty.getPosition(), 0.0 );

    AudioVoice loop;
    loop.start( Util::makeConstantStereo( 10, 1.0f ), LoopMode::Loop, 0, false, 0 );
    loop.setPosition( -3.0 );
    SW_EXPECT_NEAR( 0.0, loop.getPosition(), 0.0 );
    loop.setPosition( 9.5 );
    SW_EXPECT_NEAR( 9.5, loop.getPosition(), 0.0 );
    loop.setPosition( 10.0 );
    SW_EXPECT_NEAR( 0.0, loop.getPosition(), 0.0 );
    loop.setPosition( 25.0 );
    SW_EXPECT_NEAR( 5.0, loop.getPosition(), 0.0 );
    SW_EXPECT_FALSE( loop.isFinished() );

    AudioVoice once;
    once.start( Util::makeConstantStereo( 10, 1.0f ), LoopMode::Once, 0, false, 0 );
    once.setPosition( 9.5 );
    SW_EXPECT_FALSE( once.isFinished() );
    once.setPosition( 10.0 );
    SW_EXPECT_TRUE( once.isFinished() );
}

/** @brief [AudioVoiceTest] 길이 0 페이드는 다음 프레임에 바로 닿는다. 음수 목표는 0 이다 */
SW_TEST_CASE( AudioVoiceTest, ZeroLengthFadeIsImmediate )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );
    voice.setFade( 0.5f, 0, 0, false );
    SW_EXPECT_NEAR( 0.5f, voice.getFadeTarget(), 0.0f );
    SW_EXPECT_NEAR( 0.5f, AudioVoiceTestAccess::getFadeGain( voice ), 0.0f ); // 지연 없는 즉시 변경은 게인도 바로 바꾼다 — 뒤이은 페이드인이 여기서 출발한다
    Util::mixCenter( voice, buffer );
    SW_EXPECT_NEAR( 0.5f, Util::getLeft( buffer )[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.5f, AudioVoiceTestAccess::getFadeGain( voice ), 0.0f );
    SW_EXPECT_FALSE( voice.isFinished() );

    voice.setFade( -2.0f, 0, 0, false );
    SW_EXPECT_NEAR( 0.0f, voice.getFadeTarget(), 0.0f );

    // 0 으로 바로 내린 뒤 거는 페이드인은 0 에서 오른다(감사 036-1 — 예전에는 게인이 1 에 남아 페이드인이 없었다)
    voice.setFade( 1.0f, 100, 0, false );
    Util::mixCenter( voice, buffer );
    SW_EXPECT_NEAR( 0.01f, Util::getLeft( buffer )[0], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 페이드는 프레임마다 일정하게 움직이고, 지연 동안은 그대로이며, 목표에 닿으면 넘지 않는다 */
SW_TEST_CASE( AudioVoiceTest, FadeIsLinearAfterItsDelay )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );
    voice.setFade( 0.0f, 100, 5, false );
    Util::mixCenter( voice, buffer );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 1.0f, pLeft[4], Util::kTolerance );
    SW_EXPECT_NEAR( 0.99f, pLeft[5], Util::kTolerance );
    SW_EXPECT_NEAR( 0.5f, pLeft[54], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[200], 0.0f );
    SW_EXPECT_NEAR( 0.0f, AudioVoiceTestAccess::getFadeGain( voice ), 0.0f );
    SW_EXPECT_FALSE( voice.isFinished() );

    voice.setFade( 1.0f, 100, 0, false );
    Util::mixCenter( voice, buffer );
    SW_EXPECT_NEAR( 0.01f, pLeft[0], Util::kTolerance );
    SW_EXPECT_NEAR( 1.0f, pLeft[200], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 끝낼 페이드는 목표에 닿으면 보이스를 끝낸다. 이미 목표에 있으면 첫 프레임에 끝나 소리를 내지 않는다 */
SW_TEST_CASE( AudioVoiceTest, FadeOutStopsTheVoice )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    const float32* pLeft = Util::getLeft( buffer );

    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Loop, 0, false, 0 );
    voice.setFade( 0.0f, 10, 0, true );
    Util::mixCenter( voice, buffer );
    SW_EXPECT_TRUE( voice.isFinished() );
    SW_EXPECT_NEAR( 0.9f, pLeft[0], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[20], 0.0f );
    SW_EXPECT_TRUE( voice.getPosition() <= 11.0 );

    AudioVoice atTarget;
    atTarget.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Loop, 0, false, 0 );
    atTarget.setFade( 1.0f, 100, 0, true );
    Util::mixCenter( atTarget, buffer );
    SW_EXPECT_TRUE( atTarget.isFinished() );
    SW_EXPECT_NEAR( 0.0f, pLeft[0], 0.0f );
    SW_EXPECT_NEAR( 0.0, atTarget.getPosition(), 0.0 );
}

/** @brief [AudioVoiceTest] 일시정지는 섞지도 진행하지도 않고(가상 진행 포함), 풀면 그 자리에서 잇는다 */
SW_TEST_CASE( AudioVoiceTest, PauseHoldsThePosition )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeStereoFrom( vector<float32>( 2048, 1.0f ) ), LoopMode::Once, 0, false, 0 );
    voice.setPaused( true );
    SW_EXPECT_TRUE( voice.isPaused() );
    Util::mixCenter( voice, buffer );
    voice.advanceVirtual( 500 );
    SW_EXPECT_NEAR( 0.0f, Util::getLeft( buffer )[0], 0.0f );
    SW_EXPECT_NEAR( 0.0, voice.getPosition(), 0.0 );

    voice.setPaused( false );
    Util::mixCenter( voice, buffer );
    SW_EXPECT_NEAR( 1.0f, Util::getLeft( buffer )[0], Util::kTolerance );
    SW_EXPECT_NEAR( static_cast<float64>( AudioBlockView::kBlockFrameCount ), voice.getPosition(), 0.0 );
}

/** @brief [AudioVoiceTest] 가상 진행은 위치만 옮긴다 — 재생 속도를 따르고, 루프면 감고, 아니면 끝낸다. 시작 지연을 먼저 쓴다 */
SW_TEST_CASE( AudioVoiceTest, VirtualAdvanceMovesThePosition )
{
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 100, 1.0f ), LoopMode::Once, 0, false, 0 );
    voice.setPlaybackRate( 2.0 );
    voice.advanceVirtual( 30 );
    SW_EXPECT_NEAR( 60.0, voice.getPosition(), 0.0 );
    SW_EXPECT_FALSE( voice.isFinished() );
    voice.advanceVirtual( 20 );
    SW_EXPECT_TRUE( voice.isFinished() );

    AudioVoice loop;
    loop.start( Util::makeConstantStereo( 100, 1.0f ), LoopMode::Loop, 0, false, 0 );
    loop.advanceVirtual( 230 );
    SW_EXPECT_NEAR( 30.0, loop.getPosition(), 0.0 );
    SW_EXPECT_FALSE( loop.isFinished() );

    AudioVoice delayed;
    delayed.start( Util::makeConstantStereo( 1000, 1.0f ), LoopMode::Once, 100, false, 0 );
    delayed.advanceVirtual( 40 );
    SW_EXPECT_NEAR( 0.0, delayed.getPosition(), 0.0 );
    delayed.advanceVirtual( 110 );
    SW_EXPECT_NEAR( 50.0, delayed.getPosition(), 0.0 );
}

/** @brief [AudioVoiceTest] 가상 동안의 끝낼 페이드도 보이스를 끝내고, 페이드 중에는 프레임마다 위치가 함께 간다 */
SW_TEST_CASE( AudioVoiceTest, VirtualAdvanceRunsTheFade )
{
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 1000, 1.0f ), LoopMode::Loop, 0, false, 0 );
    voice.setFade( 0.0f, 10, 0, true );
    voice.advanceVirtual( 5 );
    SW_EXPECT_NEAR( 5.0, voice.getPosition(), 0.0 );
    SW_EXPECT_NEAR( 0.5f, AudioVoiceTestAccess::getFadeGain( voice ), Util::kTolerance );
    SW_EXPECT_FALSE( voice.isFinished() );
    voice.advanceVirtual( 500 );
    SW_EXPECT_TRUE( voice.isFinished() );
    SW_EXPECT_TRUE( voice.getPosition() <= 11.0 );

    AudioVoice instant;
    instant.start( Util::makeConstantStereo( 1000, 1.0f ), LoopMode::Loop, 0, false, 0 );
    instant.setFade( 0.0f, 0, 0, false );
    instant.advanceVirtual( 100 ); // 페이드가 닿은 뒤로는 나머지를 한 번에 나아간다 — 합이 같아야 한다
    SW_EXPECT_NEAR( 100.0, instant.getPosition(), 0.0 );
    SW_EXPECT_NEAR( 0.0f, AudioVoiceTestAccess::getFadeGain( instant ), 0.0f );
}

/** @brief [AudioVoiceTest] 가상에서 돌아오면 램프를 꺼 두었어도 0 에서 오른다 — 들리지 않던 소리가 튀어나오지 않는다 */
SW_TEST_CASE( AudioVoiceTest, ReturningFromVirtualRampsFromZero )
{
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( Util::makeConstantStereo( 2048, 1.0f ), LoopMode::Once, 0, false, 0 );
    Util::mixCenter( voice, buffer );
    voice.advanceVirtual( AudioBlockView::kBlockFrameCount );
    Util::mixCenter( voice, buffer );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 1.0f / static_cast<float32>( AudioBlockView::kBlockFrameCount ), pLeft[0], Util::kTolerance );
    SW_EXPECT_NEAR( 1.0f, pLeft[AudioBlockView::kBlockFrameCount - 1u], Util::kTolerance );
}

/** @brief [AudioVoiceTest] 로우패스 값은 20 Hz ~ 열림으로 자르고, 0.5 % 안의 변화는 무시한다(계수를 프레임마다 다시 구하지 않는다) */
SW_TEST_CASE( AudioVoiceTest, LowPassCutoffRules )
{
    AudioVoice voice;
    SW_EXPECT_NEAR( AudioMath::kFilterOpenHz, AudioVoiceTestAccess::getLowPassHz( voice ), 0.0f );
    voice.setLowPass( 1000.0f );
    SW_EXPECT_NEAR( 1000.0f, AudioVoiceTestAccess::getLowPassHz( voice ), 0.0f );
    voice.setLowPass( 1004.0f );
    SW_EXPECT_NEAR( 1000.0f, AudioVoiceTestAccess::getLowPassHz( voice ), 0.0f );
    voice.setLowPass( 1010.0f );
    SW_EXPECT_NEAR( 1010.0f, AudioVoiceTestAccess::getLowPassHz( voice ), 0.0f );
    voice.setLowPass( 1.0f );
    SW_EXPECT_NEAR( 20.0f, AudioVoiceTestAccess::getLowPassHz( voice ), 0.0f );
    voice.setLowPass( 99999.0f );
    SW_EXPECT_NEAR( AudioMath::kFilterOpenHz, AudioVoiceTestAccess::getLowPassHz( voice ), 0.0f );
}

/** @brief [AudioVoiceTest] 로우패스는 소스에 걸린다 — 가장 높은 주파수(+1 · -1 교대)는 막고, 열어 두면 그대로 지난다 */
SW_TEST_CASE( AudioVoiceTest, LowPassAttenuatesHighFrequencies )
{
    vector<float32> listValue;
    for ( uint32 frame = 0; frame < 2048; ++frame )
    {
        listValue.push_back( ( frame % 2u ) == 0 ? 1.0f : -1.0f );
    }
    const shared_ptr<const AudioClipData> pClip = Util::makeStereoFrom( listValue );
    AudioBlockBuffer                      buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    const float32* pLeft = Util::getLeft( buffer );

    AudioVoice unfiltered;
    unfiltered.start( pClip, LoopMode::Loop, 0, false, 0 );
    Util::mixCenter( unfiltered, buffer );
    Util::mixCenter( unfiltered, buffer );
    SW_EXPECT_NEAR( 1.0f, MathUtil::abs( pLeft[100] ), Util::kTolerance );

    AudioVoice filtered;
    filtered.start( pClip, LoopMode::Loop, 0, false, 0 );
    filtered.setLowPass( 200.0f );
    Util::mixCenter( filtered, buffer );
    Util::mixCenter( filtered, buffer ); // 필터가 자리 잡은 뒤를 본다
    float32 peak{ 0.0f };
    for ( uint32 frame = 0; frame < AudioBlockView::kBlockFrameCount; ++frame )
    {
        peak = MathUtil::max( peak, MathUtil::abs( pLeft[frame] ) );
    }
    SW_EXPECT_TRUE( peak < 0.01f );
}

/** @brief [AudioVoiceTest] 비우면 처음 상태다 — 클립을 놓아 수명이 끝난다 */
SW_TEST_CASE( AudioVoiceTest, ResetReleasesTheClip )
{
    shared_ptr<const AudioClipData> pClip = Util::makeConstantStereo( 100, 1.0f );
    AudioVoice                      voice;
    voice.start( pClip, LoopMode::Loop, 0, false, 0 );
    voice.setFade( 0.5f, 0, 0, false );
    voice.setLowPass( 100.0f );
    voice.setPosition( 50.0 );
    voice.setPaused( true );
    SW_EXPECT_EQUAL( pClip.get(), voice.getClip() );
    SW_EXPECT_TRUE( pClip.use_count() >= 2 );

    voice.reset();
    SW_EXPECT_NULL( voice.getClip() );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( pClip.use_count() ) );
    SW_EXPECT_FALSE( AudioVoiceTestAccess::isActive( voice ) );
    SW_EXPECT_FALSE( voice.isFinished() );
    SW_EXPECT_FALSE( voice.isPaused() );
    SW_EXPECT_NEAR( 0.0, voice.getPosition(), 0.0 );
    SW_EXPECT_NEAR( 1.0f, voice.getFadeTarget(), 0.0f );
    SW_EXPECT_NEAR( AudioMath::kFilterOpenHz, AudioVoiceTestAccess::getLowPassHz( voice ), 0.0f );
}

/** @brief [AudioVoiceTest] 스트리밍 클립은 같은 샘플의 메모리 클립과 샘플까지 같다 — 소수 속도 · 루프 이음매 포함. 메모리 클립은 창을 열지 않는다 */
SW_TEST_CASE( AudioVoiceTest, StreamedClipMatchesMemoryClip )
{
    vector<float32> listSample;
    for ( uint32 frame = 0; frame < 300; ++frame )
    {
        // 16 비트로 나누어떨어지는 값이라 메모리 클립에서도 그대로다
        listSample.push_back( static_cast<float32>( frame ) / 512.0f );
        listSample.push_back( 0.75f - static_cast<float32>( frame ) / 512.0f );
    }
    const shared_ptr<const AudioClipData> pStreamed = Util::makeStreamedStereo( listSample );
    SW_REQUIRE_TRUE( pStreamed->isStreamed() );

    AudioVoice memoryVoice;
    memoryVoice.start( Util::makeClip( listSample, 2 ), LoopMode::Loop, 0, false, 0 );
    memoryVoice.setPlaybackRate( 0.75 );
    SW_EXPECT_FALSE( AudioStreamWindowTestAccess::isOpen( AudioVoiceTestAccess::getStreamWindow( memoryVoice ) ) );

    AudioVoice streamVoice;
    streamVoice.start( pStreamed, LoopMode::Loop, 0, false, 0 );
    streamVoice.setPlaybackRate( 0.75 );
    SW_REQUIRE_TRUE( AudioStreamWindowTestAccess::isOpen( AudioVoiceTestAccess::getStreamWindow( streamVoice ) ) );

    AudioBlockBuffer memoryBuffer;
    memoryBuffer.allocate( AudioChannelLayout::Stereo );
    AudioBlockBuffer streamBuffer;
    streamBuffer.allocate( AudioChannelLayout::Stereo );
    uint32 differingCount = 0;
    for ( uint32 blockIndex = 0; blockIndex < 8; ++blockIndex )
    {
        Util::mixCenter( memoryVoice, memoryBuffer );
        Util::mixCenter( streamVoice, streamBuffer );
        for ( uint32 frame = 0; frame < AudioBlockView::kBlockFrameCount; ++frame )
        {
            const bool bSameLeft  = MathUtil::abs( Util::getLeft( memoryBuffer )[frame] - Util::getLeft( streamBuffer )[frame] ) <= 0.00001f;
            const bool bSameRight = MathUtil::abs( Util::getRight( memoryBuffer )[frame] - Util::getRight( streamBuffer )[frame] ) <= 0.00001f;
            differingCount += ( bSameLeft && bSameRight ) ? 0u : 1u;
        }
    }
    SW_EXPECT_EQUAL( 0u, differingCount ); // 창이 짧은 클립을 다 담으면 루프에 되감기가 없다 - 되감기 횟수는 여기서 보지 않는다(TestAudioStream)
}

/** @brief [AudioVoiceTest] 스트리밍을 중간에서 시작하면 첫 프레임을 읽은 적이 없어 루프 이음매는 보간하지 않고 끝 값을 잡는다 */
SW_TEST_CASE( AudioVoiceTest, StreamedSeamHoldsWithoutTheFirstFrame )
{
    const shared_ptr<const AudioClipData> pStreamed = Util::makeStreamedStereo( { 1.0f, 1.0f, 0.25f, 0.25f, 0.5f, 0.5f, 0.75f, 0.75f } );
    SW_REQUIRE_TRUE( pStreamed->isStreamed() );
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );

    AudioVoice voice;
    voice.start( pStreamed, LoopMode::Loop, 0, false, 0 );
    voice.setPosition( 3.5 );
    Util::mixCenter( voice, buffer, 2 );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 0.75f, pLeft[0], Util::kTolerance );                           // 첫 프레임(1.0)과 섞지 않는다
    SW_EXPECT_NEAR( 1.0f + ( 0.25f - 1.0f ) * 0.5f, pLeft[1], Util::kTolerance );  // 감긴 뒤 0.5
    Util::mixCenter( voice, buffer, 3 );                                           // 위치 1.5, 2.5, 3.5
    SW_EXPECT_NEAR( 0.75f + ( 1.0f - 0.75f ) * 0.5f, pLeft[2], Util::kTolerance ); // 이제 첫 프레임을 읽어 두어 보간한다
}

/** @brief [AudioVoiceTest] 비루프 스트리밍도 끝에서 끝나고, 스트림 끝을 넘는 읽기로 튀지 않는다 */
SW_TEST_CASE( AudioVoiceTest, StreamedVoiceEndsAtTheLastFrame )
{
    const shared_ptr<const AudioClipData> pStreamed = Util::makeStreamedStereo( { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f } );
    SW_REQUIRE_TRUE( pStreamed->isStreamed() );
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    AudioVoice voice;
    voice.start( pStreamed, LoopMode::Once, 0, false, 0 );
    Util::mixCenter( voice, buffer );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_NEAR( 0.5f, pLeft[2], Util::kTolerance );
    SW_EXPECT_NEAR( 0.0f, pLeft[3], 0.0f );
    SW_EXPECT_TRUE( voice.isFinished() );
}

/**
 * @brief [AudioVoiceTest] 풀이 차면 새 보이스가 더 낮은 우선순위 보이스를 뺏는다 — 전에는 우선순위와 상관없이 새 소리를 버렸다(감사 S-10).
 *        같은 우선순위 안에서는 가상 보이스가 먼저 뺏긴다. 같거나 낮은 우선순위의 새 보이스는 뺏지 못하고 버린 수로 센다.
 */
SW_TEST_CASE( AudioVoiceTest, HighPriorityStealsWhenPoolIsFull )
{
    AudioVoicePool pool;
    pool.reset( 3, 0 ); // 여분 슬롯이 없으면 뺏긴 보이스는 바로 놓인다
    const int32 arrPriority[] = { 10, 10, 50 };
    for ( uint32 index = 0; index < 3; ++index )
    {
        AudioVoiceSlot* pSlot = pool.allocate( arrPriority[index], 0 );
        SW_REQUIRE_NOT_NULL( pSlot );
        pSlot->_priority   = arrPriority[index];
        pSlot->_playingID  = SoundPlayingID{ index + 1 };
        pSlot->_audibility = 1.0f;
    }
    pool.begin()[1]._bVirtual = true; // 둘째(우선순위 10)는 들리지 않는다

    SW_EXPECT_NULL( pool.allocate( 10, 0 ) ); // 같은 우선순위는 뺏지 못한다
    SW_EXPECT_EQUAL( uint64{ 1 }, pool.getDroppedCount() );

    AudioVoiceSlot* pStolen = pool.allocate( 80, 0 );
    SW_REQUIRE_NOT_NULL( pStolen );
    SW_EXPECT_TRUE( pStolen == pool.begin() + 1 ); // 가장 낮은 우선순위 중 가상 보이스
    SW_EXPECT_TRUE( pStolen->_bInUse );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( pStolen->_playingID.getValue() ) ); // 비운 채로 준다
    SW_EXPECT_EQUAL( uint64{ 1 }, pool.getStolenCount() );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( pool.begin()[0]._playingID.getValue() ) ); // 다른 보이스는 그대로다
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( pool.begin()[2]._playingID.getValue() ) );
}

/**
 * @brief [AudioVoiceTest] 들리게 섞이던 보이스를 뺏으면 그 보이스는 자기 슬롯에서 페이드아웃하고(멈춤 예약) 새 보이스는 여분 슬롯을 받는다 — 바로 끊으면 파형이 잘려 클릭이 났다(감사 S-10).
 *        줄어드는 보이스는 다시 뺏지 않고 산 보이스 수에 세지 않는다. 여분이 없으면 바로 끊고 그 수를 센다.
 */
SW_TEST_CASE( AudioVoiceTest, StolenAudibleVoiceFadesOutInItsSlot )
{
    using Util                   = AudioVoiceTestUtil;
    constexpr uint32 kFadeFrames = 480;
    AudioVoicePool   pool;
    pool.reset( 2, 1 );
    for ( uint32 index = 0; index < 2; ++index )
    {
        AudioVoiceSlot* pSlot = pool.allocate( 10, kFadeFrames );
        SW_REQUIRE_NOT_NULL( pSlot );
        pSlot->_priority        = 10;
        pSlot->_playingID       = SoundPlayingID{ index + 1 };
        pSlot->_bMixedLastBlock = true; // 지난 블록에 들렸다
        pSlot->_voice.start( Util::makeConstantStereo( 4800, 0.5f ), LoopMode::Loop, 0, false, 0 );
    }

    AudioVoiceSlot* pNew = pool.allocate( 80, kFadeFrames );
    SW_REQUIRE_NOT_NULL( pNew );
    SW_EXPECT_TRUE( pNew == pool.begin() + 2 );     // 여분 슬롯
    const AudioVoiceSlot& stolen = pool.begin()[1]; // 같은 우선순위 안에서 나중에 낸 쪽
    SW_EXPECT_TRUE( stolen._bStolen );
    SW_EXPECT_TRUE( stolen._bInUse );
    SW_EXPECT_NEAR( 0.0f, stolen._voice.getFadeTarget(), 0.0f ); // 0 으로 줄이고 멈춘다
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( stolen._playingID.getValue() ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, pool.getHardStolenCount() );

    // 줄어드는 보이스는 다시 뺏지 않는다 — 남은 산 보이스(1)를 뺏는데 여분이 없어 바로 끊는다.
    AudioVoiceSlot* pSecond = pool.allocate( 90, kFadeFrames );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_TRUE( pSecond == pool.begin() );
    SW_EXPECT_EQUAL( uint64{ 1 }, pool.getHardStolenCount() );
    SW_EXPECT_EQUAL( uint64{ 2 }, pool.getStolenCount() );
}

/**
 * @brief [AudioVoiceTest] 실제 보이스 예산에서 밀린, 지난 블록에 들리던 보이스는 바로 가상이 되지 않고 한 블록 0 으로 줄여 섞인 뒤 가상이 된다 — 바로 빼면 클릭이 났다(감사 S-10).
 *        가상인 동안 위치는 이어 가고, 다시 예산에 들면 0 에서 오른다(`ReturningFromVirtualRampsFromZero`).
 */
SW_TEST_CASE( AudioVoiceTest, BudgetDemotionSilencesOneBlockFirst )
{
    AudioVoicePool pool;
    pool.reset( 2, 0 );
    for ( uint32 index = 0; index < 2; ++index )
    {
        AudioVoiceSlot* pSlot = pool.allocate( 50, 0 );
        SW_REQUIRE_NOT_NULL( pSlot );
        pSlot->_priority        = index == 0 ? 80 : 10;
        pSlot->_playingID       = SoundPlayingID{ index + 1 };
        pSlot->_audibility      = 1.0f;
        pSlot->_bMixedLastBlock = true;
    }
    AudioVoiceSlot& loser = pool.begin()[1];

    pool.selectRealVoices( 0.001f, 1 );
    SW_EXPECT_FALSE( loser._bVirtual );
    SW_EXPECT_TRUE( loser._bSilenceThisBlock );
    SW_EXPECT_FALSE( pool.begin()[0]._bSilenceThisBlock );

    loser._bMixedLastBlock = false; // 엔진이 0 으로 줄여 섞은 뒤 적는 값
    pool.selectRealVoices( 0.001f, 1 );
    SW_EXPECT_TRUE( loser._bVirtual );
    SW_EXPECT_FALSE( loser._bSilenceThisBlock );
}

/** @brief [AudioVoiceTest] 목표 게인을 0 으로 두면 한 블록 동안 지금 게인에서 0 으로 줄고(클릭 없음) 페이드 상태는 그대로다 */
SW_TEST_CASE( AudioVoiceTest, SilencedTargetRampsToZeroAcrossTheBlock )
{
    using Util = AudioVoiceTestUtil;
    AudioVoice       voice;
    AudioBlockBuffer buffer;
    buffer.allocate( AudioChannelLayout::Stereo );
    voice.start( Util::makeConstantStereo( AudioBlockView::kBlockFrameCount * 4, 1.0f ), LoopMode::Once, 0, false, 0 );
    Util::mixCenter( voice, buffer ); // 게인이 1 로 섰다
    voice.silenceTarget();
    buffer.clear( AudioBlockView::kBlockFrameCount );
    voice.mix( buffer.makeView( AudioBlockView::kBlockFrameCount ) );
    const float32* pLeft = Util::getLeft( buffer );
    SW_EXPECT_TRUE( pLeft[0] > 0.5f );                                                    // 블록 처음은 아직 크다
    SW_EXPECT_TRUE( pLeft[AudioBlockView::kBlockFrameCount - 1] < 0.05f );                // 끝에서 0 에 닿는다
    SW_EXPECT_NEAR( 1.0f, AudioVoiceTestAccess::getFadeGain( voice ), Util::kTolerance ); // 페이드 상태는 그대로다
    SW_EXPECT_FALSE( voice.isFinished() );
}

SW_TEST_FILE_END()
