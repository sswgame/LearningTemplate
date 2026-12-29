/**
 * @file TestAudioEffectBench.cpp
 * @brief 버스 이펙트 중 지연선이 든 것(리버브 · 딜레이 · 리미터)이 블록을 처리하는 비용입니다. 시간 문턱은 두지 않고 값을 로그(`AudioEffectBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=AudioEffectBenchTest.*` 5 번, 줄마다 중앙값. 지연선 구현을 바꾼 커밋 둘(앞 · 뒤)에서 같은 명령을 돌려 견준다.
 *          값은 프레임 1000 개를 처리하는 ns 다. 스테레오와 7.1(채널 8)을 함께 잰다 — 채널이 많을수록 프레임당 지연선 접근이 늘어난다.
 *          출력 합(`checksum`)을 함께 찍어 최적화가 처리를 지우지 못하게 한다. 입력은 고정 씨앗의 잡음이라 두 커밋의 합이 같으면 소리가 같다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/DSP/AudioEffect.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAudioEffectBench )
using namespace sw;

namespace
{
    struct AudioEffectBenchInternal
    {
        static constexpr uint32 kBlockCount = 4000;

        /** @brief 고정 씨앗의 선형 합동 잡음 [-0.5, 0.5) 입니다(두 커밋이 같은 입력을 받는다). */
        static float32 nextNoise( uint32& inoutState )
        {
            inoutState = inoutState * 1664525u + 1013904223u;
            return static_cast<float32>( inoutState >> 8 ) / static_cast<float32>( 1u << 24 ) - 0.5f;
        }

        static AudioEffectParameterDef makeParameter( const utf8* pName, float32 value )
        {
            AudioEffectParameterDef parameter;
            parameter._name  = hashed_string( pName );
            parameter._value = value;
            return parameter;
        }

        /** @brief @p pType 이펙트(파라미터는 @p listParameter)를 @p layout 의 블록 `kBlockCount` 개에 통과시킨 시간을 로그로 남깁니다. 출력 합을 돌려줍니다(0 이 아니다). */
        static float64 measure( const utf8* pType, const vector<AudioEffectParameterDef>& listParameter, AudioChannelLayout layout, const utf8* pLayoutName )
        {
            AudioEffectDef desc;
            desc._type          = hashed_string( pType );
            desc._listParameter = listParameter;
            unique_ptr<AudioEffect> pEffect = AudioEffectRegistry::createEffect( desc, layout );
            if ( pEffect == nullptr )
                return 0.0;

            AudioBlockBuffer buffer;
            buffer.allocate( layout );
            const AudioBlockView block = buffer.makeView( AudioBlockView::kBlockFrameCount );
            uint32               state = 12345;
            vector<float32>      listSource( static_cast<size_t>( block._channelCount ) * AudioBlockView::kBlockFrameCount );
            for ( float32& sample : listSource )
            {
                sample = nextNoise( state );
            }

            float64         checksum = 0.0;
            const Stopwatch watch;
            for ( uint32 blockIndex = 0; blockIndex < kBlockCount; ++blockIndex )
            {
                for ( uint32 channel = 0; channel < block._channelCount; ++channel )
                {
                    float32* pChannel = block.getChannel( channel );
                    for ( uint32 frameIndex = 0; frameIndex < block._frameCount; ++frameIndex )
                    {
                        pChannel[frameIndex] = listSource[static_cast<size_t>( channel ) * AudioBlockView::kBlockFrameCount + frameIndex];
                    }
                }
                pEffect->process( block );
                checksum += static_cast<float64>( block.getChannel( 0 )[block._frameCount - 1] );
            }
            const int64 elapsedNanos = watch.getElapsed().toNanoseconds();
            const int64 frameCount   = static_cast<int64>( kBlockCount ) * AudioBlockView::kBlockFrameCount;
            SW_LOG_INFO_ID( "AudioEffectBenchTest.EffectCost", "%# %#: %# ns per 1000 frames (checksum %#)", pType, pLayoutName, elapsedNanos * 1000 / frameCount, checksum );
            return checksum;
        }
    };
    using Internal = AudioEffectBenchInternal;
} // namespace

/** @brief [AudioEffectBenchTest] 리버브(콤 8 + 올패스 4 + 사전 지연, 젖은 채널마다)의 블록 처리 비용 — 스테레오와 7.1 */
SW_TEST_CASE( AudioEffectBenchTest, ReverbCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    vector<AudioEffectParameterDef> listParameter;
    listParameter.push_back( Internal::makeParameter( "preDelayMs", 20.0f ) );
    SW_EXPECT_TRUE( Internal::measure( "Reverb", listParameter, AudioChannelLayout::Stereo, "stereo" ) != 0.0 );
    SW_EXPECT_TRUE( Internal::measure( "Reverb", listParameter, AudioChannelLayout::Surround71, "7.1" ) != 0.0 );
}

/** @brief [AudioEffectBenchTest] 딜레이(2 초 교차 지연선, 읽기 위치가 파라미터)의 블록 처리 비용 — 스테레오와 7.1 */
SW_TEST_CASE( AudioEffectBenchTest, DelayCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    vector<AudioEffectParameterDef> listParameter;
    listParameter.push_back( Internal::makeParameter( "timeMs", 250.0f ) );
    listParameter.push_back( Internal::makeParameter( "feedback", 0.5f ) );
    SW_EXPECT_TRUE( Internal::measure( "Delay", listParameter, AudioChannelLayout::Stereo, "stereo" ) != 0.0 );
    SW_EXPECT_TRUE( Internal::measure( "Delay", listParameter, AudioChannelLayout::Surround71, "7.1" ) != 0.0 );
}

/** @brief [AudioEffectBenchTest] 리미터(미리 보기 지연선 + 상자 평균 링 + 단조 덱)의 블록 처리 비용 — 스테레오와 7.1 */
SW_TEST_CASE( AudioEffectBenchTest, LimiterCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    vector<AudioEffectParameterDef> listParameter;
    listParameter.push_back( Internal::makeParameter( "ceilingDb", -6.0f ) );
    SW_EXPECT_TRUE( Internal::measure( "Limiter", listParameter, AudioChannelLayout::Stereo, "stereo" ) != 0.0 );
    SW_EXPECT_TRUE( Internal::measure( "Limiter", listParameter, AudioChannelLayout::Surround71, "7.1" ) != 0.0 );
}

SW_TEST_FILE_END()
