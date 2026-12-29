// AudioDSPTest — 버스 이펙트(바이쿼드 · 컴프레서 · 리미터 · 리버브 · 딜레이)를 버퍼에서 숫자로 측정한다. 장치 · 믹서 없음.
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/DSP/AudioBiquadFilter.h"
#include "Engine/Audio/DSP/AudioEffect.h"

#include "Framework/TestCaseRegistration.h"

#include <cmath>

namespace sw
{
    /** @struct AudioBiquadCoefficientsTestAccess @brief `AudioBiquadCoefficients` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioBiquadCoefficientsTestAccess
    {
        static float32 computeMagnitude( const AudioBiquadCoefficients& self, float32 frequencyHz, float32 sampleRate )
        {
            // H(z) = (b0 + b1 z⁻¹ + b2 z⁻²) / (1 + a1 z⁻¹ + a2 z⁻²), z = e^{jω}.
            const float64 omega         = 2.0 * MathUtil::kPi64 * static_cast<float64>( frequencyHz ) / static_cast<float64>( sampleRate );
            const float64 cos1          = MathUtil::cos( omega );
            const float64 sin1          = MathUtil::sin( omega );
            const float64 cos2          = MathUtil::cos( 2.0 * omega );
            const float64 sin2          = MathUtil::sin( 2.0 * omega );
            const float64 numeratorReal = static_cast<float64>( self._b0 ) + static_cast<float64>( self._b1 ) * cos1 + static_cast<float64>( self._b2 ) * cos2;
            const float64 numeratorImag = -( static_cast<float64>( self._b1 ) * sin1 + static_cast<float64>( self._b2 ) * sin2 );
            const float64 denomReal     = 1.0 + static_cast<float64>( self._a1 ) * cos1 + static_cast<float64>( self._a2 ) * cos2;
            const float64 denomImag     = -( static_cast<float64>( self._a1 ) * sin1 + static_cast<float64>( self._a2 ) * sin2 );
            const float64 numerator     = MathUtil::sqrt( numeratorReal * numeratorReal + numeratorImag * numeratorImag );
            const float64 denominator   = MathUtil::sqrt( denomReal * denomReal + denomImag * denomImag );
            return denominator <= 0.0 ? 0.0f : static_cast<float32>( numerator / denominator );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestAudioDSP )

namespace
{
    struct AudioDSPTestInternal
    {
        /** @brief 교차 스테레오 @p pInterleaved 의 @p frameCount 프레임(한 블록 이하)을 이펙트에 통과시킵니다. */
        static void processEffect( sw::AudioEffect& effect, float32* pInterleaved, uint32 frameCount )
        {
            constexpr uint32     kChannelCount = sw::AudioChannelLayoutInfo::kStereoChannelCount;
            sw::AudioBlockBuffer buffer;
            buffer.allocate( sw::AudioChannelLayout::Stereo );
            const sw::AudioBlockView block = buffer.makeView( frameCount );
            for ( uint32 channelIndex = 0; channelIndex < kChannelCount; ++channelIndex )
            {
                for ( uint32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
                {
                    block.getChannel( channelIndex )[frameIndex] = pInterleaved[frameIndex * kChannelCount + channelIndex];
                }
            }
            effect.process( block );
            for ( uint32 channelIndex = 0; channelIndex < kChannelCount; ++channelIndex )
            {
                for ( uint32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
                {
                    pInterleaved[frameIndex * kChannelCount + channelIndex] = block.getChannel( channelIndex )[frameIndex];
                }
            }
        }

        static float32 computeRms( const sw::vector<float32>& listSample, uint32 channel, uint32 firstFrame, uint32 frameCount )
        {
            float64 sum = 0.0;
            for ( uint32 frameIndex = firstFrame; frameIndex < firstFrame + frameCount; ++frameIndex )
            {
                const float64 value = static_cast<float64>( listSample[static_cast<size_t>( frameIndex ) * 2 + channel] );
                sum += value * value;
            }
            return static_cast<float32>( sw::MathUtil::sqrt( sum / static_cast<float64>( frameCount ) ) );
        }

        static float32 computePeak( const sw::vector<float32>& listSample, uint32 channel, uint32 firstFrame, uint32 frameCount )
        {
            float32 peak = 0.0f;
            for ( uint32 frameIndex = firstFrame; frameIndex < firstFrame + frameCount; ++frameIndex )
            {
                peak = sw::MathUtil::max( peak, sw::MathUtil::abs( listSample[static_cast<size_t>( frameIndex ) * 2 + channel] ) );
            }
            return peak;
        }

        /** @brief @p frequencyHz 성분의 진폭입니다(그 주파수 하나의 DFT). */
        static float32 computeToneAmplitude( const sw::vector<float32>& listSample, uint32 channel, uint32 firstFrame, uint32 frameCount, float32 frequencyHz )
        {
            float64 real      = 0.0;
            float64 imaginary = 0.0;
            for ( uint32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
            {
                const float64 phase = 2.0 * 3.14159265358979323846 * static_cast<float64>( frequencyHz ) * static_cast<float64>( frameIndex ) / static_cast<float64>( sw::AudioBlockView::kSampleRate );
                const float64 value = static_cast<float64>( listSample[static_cast<size_t>( firstFrame + frameIndex ) * 2 + channel] );
                real += value * sw::MathUtil::cos( phase );
                imaginary += value * sw::MathUtil::sin( phase );
            }
            return static_cast<float32>( 2.0 * sw::MathUtil::sqrt( real * real + imaginary * imaginary ) / static_cast<float64>( frameCount ) );
        }

        /** @brief 이름의 이펙트를 만들고 파라미터를 이름으로 겁니다. */
        static sw::unique_ptr<sw::AudioEffect> createEffect( const utf8* pType, std::initializer_list<sw::pair<const utf8*, float32>> listParameter )
        {
            sw::AudioEffectDef desc;
            desc._type                              = sw::hashed_string( pType );
            sw::unique_ptr<sw::AudioEffect> pEffect = sw::AudioEffectRegistry::createEffect( desc, sw::AudioChannelLayout::Stereo );
            if ( pEffect == nullptr )
                return pEffect;
            for ( const sw::pair<const utf8*, float32>& parameter : listParameter )
            {
                const sw::optional<uint32> parameterIndex = pEffect->findParameterIndex( sw::hashed_string( parameter.first ) );
                if ( parameterIndex.has_value() == false )
                {
                    pEffect.reset();
                    return pEffect;
                }
                pEffect->setParameter( *parameterIndex, parameter.second );
            }
            return pEffect;
        }

        /** @brief 두 채널 같은 사인 버퍼(스테레오 교차)입니다. */
        static sw::vector<float32> makeStereoSine( float32 frequencyHz, float32 amplitude, uint32 frameCount )
        {
            sw::vector<float32> listSample( static_cast<size_t>( frameCount ) * 2 );
            for ( uint32 frameIndex = 0; frameIndex < frameCount; ++frameIndex )
            {
                const float64 phase                                   = 2.0 * 3.14159265358979323846 * static_cast<float64>( frequencyHz ) * static_cast<float64>( frameIndex ) / 48000.0;
                const float32 value                                   = amplitude * static_cast<float32>( sw::MathUtil::sin( phase ) );
                listSample[static_cast<size_t>( frameIndex ) * 2]     = value;
                listSample[static_cast<size_t>( frameIndex ) * 2 + 1] = value;
            }
            return listSample;
        }

        /** @brief 사인을 이펙트에 통과시켜 정상 상태(앞 0.1 초를 버린 4800 프레임)의 그 주파수 이득(dB)입니다. */
        static float32 measureGainDb( sw::AudioEffect& effect, float32 frequencyHz )
        {
            effect.reset();
            constexpr uint32    kFrameCount = 9600;
            sw::vector<float32> listSample  = makeStereoSine( frequencyHz, 0.25f, kFrameCount );
            for ( uint32 offset = 0; offset < kFrameCount; offset += sw::AudioBlockView::kBlockFrameCount )
            {
                AudioDSPTestInternal::processEffect( effect, listSample.data() + static_cast<size_t>( offset ) * 2, sw::MathUtil::min( sw::AudioBlockView::kBlockFrameCount, kFrameCount - offset ) );
            }
            const float32 amplitude = AudioDSPTestInternal::computeToneAmplitude( listSample, 0, 4800, 4800, frequencyHz );
            return sw::AudioMath::linearToDb( amplitude / 0.25f );
        }

        /** @brief 버퍼 전체를 블록으로 나눠 처리합니다. */
        static void processAll( sw::AudioEffect& effect, sw::vector<float32>& inoutListSample )
        {
            const uint32 frameCount = static_cast<uint32>( inoutListSample.size() / 2 );
            for ( uint32 offset = 0; offset < frameCount; offset += sw::AudioBlockView::kBlockFrameCount )
            {
                AudioDSPTestInternal::processEffect( effect, inoutListSample.data() + static_cast<size_t>( offset ) * 2, sw::MathUtil::min( sw::AudioBlockView::kBlockFrameCount, frameCount - offset ) );
            }
        }

        /** @brief 임펄스(첫 샘플 1) 버퍼입니다. */
        static sw::vector<float32> makeImpulse( uint32 frameCount )
        {
            sw::vector<float32> listSample( static_cast<size_t>( frameCount ) * 2, 0.0f );
            listSample[0] = 1.0f;
            listSample[1] = 1.0f;
            return listSample;
        }
    };
} // namespace

/**
 * @brief [AudioDSPTest] 바이쿼드의 크기 응답 — 세 점(100 Hz · 1 kHz · 10 kHz)에서 처리 결과가 해석식 · 교과서 값과 맞는다
 * @details 2 차 버터워스 로우패스(Q = 1/√2)는 컷오프에서 -3.01 dB, 통과대역 0 dB, 10 배 위에서 약 -40 dB(쌍선형 변환으로 조금 더 깊다).
 *          하이패스는 그 거울, 피킹 +6 dB 는 중심에서 +6 dB 이고 멀리서는 0 dB 다.
 */
SW_TEST_CASE( AudioDSPTest, BiquadFrequencyResponseAtPoints )
{
    sw::unique_ptr<sw::AudioEffect> pLowPass = AudioDSPTestInternal::createEffect( "LowPass", {
                                                                                                  {"frequencyHz",     1000.0f},
                                                                                                  {          "q", 0.70710678f}
    } );
    SW_REQUIRE_TRUE( pLowPass != nullptr );
    SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::measureGainDb( *pLowPass, 100.0f ), 0.1f );
    SW_EXPECT_NEAR( -3.01f, AudioDSPTestInternal::measureGainDb( *pLowPass, 1000.0f ), 0.1f );
    const float32 lowPassAt10k = AudioDSPTestInternal::measureGainDb( *pLowPass, 10000.0f );
    SW_EXPECT_TRUE( -46.0f < lowPassAt10k && lowPassAt10k < -39.0f );
    const sw::AudioBiquadCoefficients lowPassCoefficients = sw::AudioBiquadCoefficients::make( &sw::AudioBiquadRaw::makeLowPass, 1000.0f, 0.70710678f, 0.0f, 48000.0f );
    SW_EXPECT_NEAR( sw::AudioMath::linearToDb( sw::AudioBiquadCoefficientsTestAccess::computeMagnitude( lowPassCoefficients, 10000.0f, 48000.0f ) ), lowPassAt10k, 0.2f );

    sw::unique_ptr<sw::AudioEffect> pHighPass = AudioDSPTestInternal::createEffect( "HighPass", {
                                                                                                    {"frequencyHz",     1000.0f},
                                                                                                    {          "q", 0.70710678f}
    } );
    SW_REQUIRE_TRUE( pHighPass != nullptr );
    const float32 highPassAt100 = AudioDSPTestInternal::measureGainDb( *pHighPass, 100.0f );
    SW_EXPECT_TRUE( -42.0f < highPassAt100 && highPassAt100 < -38.0f );
    SW_EXPECT_NEAR( -3.01f, AudioDSPTestInternal::measureGainDb( *pHighPass, 1000.0f ), 0.1f );
    SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::measureGainDb( *pHighPass, 10000.0f ), 0.1f );

    sw::unique_ptr<sw::AudioEffect> pPeaking = AudioDSPTestInternal::createEffect( "Peaking", {
                                                                                                  {"frequencyHz", 1000.0f},
                                                                                                  {          "q",    1.0f},
                                                                                                  {     "gainDb",    6.0f}
    } );
    SW_REQUIRE_TRUE( pPeaking != nullptr );
    SW_EXPECT_NEAR( 6.0f, AudioDSPTestInternal::measureGainDb( *pPeaking, 1000.0f ), 0.1f );
    SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::measureGainDb( *pPeaking, 100.0f ), 0.3f );
    SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::measureGainDb( *pPeaking, 10000.0f ), 0.3f );

    // 로우패스를 활짝 열면(20 kHz) 신호를 건드리지 않는다 — 스냅샷이 평소엔 이 상태로 둔다.
    sw::unique_ptr<sw::AudioEffect> pOpen = AudioDSPTestInternal::createEffect( "LowPass", {
                                                                                               { "frequencyHz", 20000.0f }
    } );
    SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::measureGainDb( *pOpen, 10000.0f ), 1e-3f );
}

/**
 * @brief [AudioDSPTest] 컴프레서 — 임계값 위는 (입력 − 임계값)·(1 − 1/비율) 만큼 줄이고, 임계값 아래는 건드리지 않는다
 * @details -6.02 dBFS 사인 · 임계값 -24 dB · 비율 4 · 니 0 이면 출력 피크는 -24 + 18.02/4 = -19.5 dB, 감소량 13.5 dB 다.
 */
SW_TEST_CASE( AudioDSPTest, CompressorGainReduction )
{
    sw::unique_ptr<sw::AudioEffect> pCompressor = AudioDSPTestInternal::createEffect(
        "Compressor", {
                          {"thresholdDb", -24.0f},
                          {      "ratio",   4.0f},
                          {     "kneeDb",   0.0f},
                          {   "attackMs",   1.0f},
                          {  "releaseMs", 200.0f},
                          {   "makeupDb",   0.0f}
    } );
    SW_REQUIRE_TRUE( pCompressor != nullptr );

    sw::vector<float32> listLoud = AudioDSPTestInternal::makeStereoSine( 1000.0f, 0.5f, 48000 );
    AudioDSPTestInternal::processAll( *pCompressor, listLoud );
    const float32 loudPeakDb = sw::AudioMath::linearToDb( AudioDSPTestInternal::computePeak( listLoud, 0, 43200, 4800 ) );
    SW_EXPECT_NEAR( -19.5f, loudPeakDb, 0.75f );

    pCompressor->reset();
    sw::vector<float32> listQuiet = AudioDSPTestInternal::makeStereoSine( 1000.0f, 0.01f, 48000 );
    AudioDSPTestInternal::processAll( *pCompressor, listQuiet );
    SW_EXPECT_NEAR( -40.0f, sw::AudioMath::linearToDb( AudioDSPTestInternal::computePeak( listQuiet, 0, 43200, 4800 ) ), 0.1f );

    // 메이크업 게인은 그대로 더해진다.
    const sw::optional<uint32> makeupIndex = pCompressor->findParameterIndex( sw::hashed_string( "makeupDb" ) );
    SW_REQUIRE_TRUE( makeupIndex.has_value() );
    pCompressor->setParameter( *makeupIndex, 6.0f );
    pCompressor->reset();
    listQuiet = AudioDSPTestInternal::makeStereoSine( 1000.0f, 0.01f, 48000 );
    AudioDSPTestInternal::processAll( *pCompressor, listQuiet );
    SW_EXPECT_NEAR( -34.0f, sw::AudioMath::linearToDb( AudioDSPTestInternal::computePeak( listQuiet, 0, 43200, 4800 ) ), 0.1f );
}

/**
 * @brief [AudioDSPTest] 리미터 — +6 dBFS 입력에서도 출력 피크가 천장(-1 dBFS)을 한 샘플도 넘지 않고, 작은 신호는 늦춰지기만 한다
 */
SW_TEST_CASE( AudioDSPTest, LimiterHoldsTheCeiling )
{
    sw::unique_ptr<sw::AudioEffect> pLimiter = AudioDSPTestInternal::createEffect( "Limiter", {
                                                                                                  {  "ceilingDb", -1.0f},
                                                                                                  {"lookaheadMs",  2.0f},
                                                                                                  {  "releaseMs", 50.0f}
    } );
    SW_REQUIRE_TRUE( pLimiter != nullptr );
    const float32 ceiling = sw::AudioMath::dbToLinear( -1.0f );

    sw::vector<float32> listLoud = AudioDSPTestInternal::makeStereoSine( 220.0f, 2.0f, 48000 );
    // 갑자기 튀는 샘플(트랜지언트)도 섞는다.
    listLoud[size_t{ 20000 } * 2] = 4.0f;
    AudioDSPTestInternal::processAll( *pLimiter, listLoud );
    SW_EXPECT_TRUE( AudioDSPTestInternal::computePeak( listLoud, 0, 0, 48000 ) <= ceiling + 1e-5f );
    SW_EXPECT_TRUE( AudioDSPTestInternal::computePeak( listLoud, 0, 24000, 24000 ) > ceiling * 0.9f );

    pLimiter->reset();
    sw::vector<float32>       listQuiet    = AudioDSPTestInternal::makeStereoSine( 220.0f, 0.1f, 9600 );
    const sw::vector<float32> listOriginal = listQuiet;
    AudioDSPTestInternal::processAll( *pLimiter, listQuiet );
    // 미리 보기 2 ms = 96 프레임 늦춘 같은 소리다.
    for ( uint32 frameIndex = 96; frameIndex < 9600; frameIndex += 37 )
    {
        SW_EXPECT_NEAR( listOriginal[( frameIndex - 96 ) * 2], listQuiet[frameIndex * 2], 1e-5f );
    }
}

/**
 * @brief [AudioDSPTest] 리버브 — 임펄스 뒤에 꼬리가 남고, 방이 클수록 길다. wet 0 · dry 1 이면 입력 그대로다
 */
SW_TEST_CASE( AudioDSPTest, ReverbTailGrowsWithRoomSize )
{
    float32       arrLateRms[2]  = { 0.0f, 0.0f };
    const float32 arrRoomSize[2] = { 0.3f, 0.9f };
    for ( uint32 caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        sw::unique_ptr<sw::AudioEffect> pReverb = AudioDSPTestInternal::createEffect( "Reverb", {
                                                                                                    {"roomSize", arrRoomSize[caseIndex]},
                                                                                                    {     "wet",                   1.0f},
                                                                                                    {     "dry",                   0.0f}
        } );
        SW_REQUIRE_TRUE( pReverb != nullptr );
        sw::vector<float32> listSample = AudioDSPTestInternal::makeImpulse( 72000 );
        AudioDSPTestInternal::processAll( *pReverb, listSample );
        // 첫 반사(가장 짧은 콤 ≈ 24 ms) 전에는 조용하다.
        SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::computePeak( listSample, 0, 1, 1000 ), 1e-6f );
        arrLateRms[caseIndex] = AudioDSPTestInternal::computeRms( listSample, 0, 48000, 24000 );
        SW_EXPECT_TRUE( AudioDSPTestInternal::computeRms( listSample, 0, 2400, 9600 ) > 1e-3f );
    }
    // 1 초 뒤의 꼬리: 큰 방이 훨씬 남는다.
    SW_EXPECT_TRUE( arrLateRms[1] > arrLateRms[0] * 10.0f );

    sw::unique_ptr<sw::AudioEffect> pDryOnly = AudioDSPTestInternal::createEffect( "Reverb", {
                                                                                                 {"wet", 0.0f},
                                                                                                 {"dry", 1.0f}
    } );
    sw::vector<float32>             listSine = AudioDSPTestInternal::makeStereoSine( 440.0f, 0.3f, 4800 );
    const sw::vector<float32>       listCopy = listSine;
    AudioDSPTestInternal::processAll( *pDryOnly, listSine );
    SW_EXPECT_TRUE( listSine == listCopy );
}

/**
 * @brief [AudioDSPTest] 딜레이 — 첫 에코는 지연 시간에 wet 크기로, 다음은 두 배 시간에 wet·feedback 크기로 온다
 */
SW_TEST_CASE( AudioDSPTest, DelayEchoLandsAtTheDelayTime )
{
    sw::unique_ptr<sw::AudioEffect> pDelay = AudioDSPTestInternal::createEffect( "Delay", {
                                                                                              {  "timeMs", 100.0f},
                                                                                              {"feedback",   0.5f},
                                                                                              {     "wet",   0.5f},
                                                                                              {     "dry",   1.0f}
    } );
    SW_REQUIRE_TRUE( pDelay != nullptr );
    sw::vector<float32> listSample = AudioDSPTestInternal::makeImpulse( 14400 );
    AudioDSPTestInternal::processAll( *pDelay, listSample );
    SW_EXPECT_NEAR( 1.0f, listSample[0], 1e-6f );
    SW_EXPECT_NEAR( 0.5f, listSample[4800 * 2], 1e-6f );
    SW_EXPECT_NEAR( 0.25f, listSample[9600 * 2], 1e-6f );
    SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::computePeak( listSample, 0, 1, 4799 ), 1e-6f );
    SW_EXPECT_NEAR( 0.0f, AudioDSPTestInternal::computePeak( listSample, 0, 4801, 4799 ), 1e-6f );
}

SW_TEST_FILE_END()
