#include "pch.h"

#include "Engine/Audio/DSP/AudioBiquadFilter.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/AudioMath.h"

namespace sw
{
    namespace
    {
        constexpr float64 kShelfGainDbDivisor = 40.0;  ///< RBJ 식의 A = 10^(dB / 40) — 진폭의 제곱근이라 `AudioMath::kAmplitudeDbScale` 의 두 배다
        constexpr float64 kMaxFrequencyRatio  = 0.999; ///< 나이퀴스트 바로 아래에서 멈춘다
        constexpr float64 kMinQ               = 0.01;

        /** @brief cookbook 식이 쓰는 중간 값입니다. */
        struct BiquadTerm
        {
            float64 _cosOmega;
            float64 _alpha;
            float64 _amplitude; ///< A = 10^(gainDb / 40). Peaking · 셸빙만 쓴다
        };

        /** @brief a0 로 나누기 전의 계수입니다. */
        struct BiquadRaw
        {
            float64 _b0;
            float64 _b1;
            float64 _b2;
            float64 _a0;
            float64 _a1;
            float64 _a2;
        };

        BiquadRaw makeLowPass( const BiquadTerm& term )
        {
            const float64 cosOmega = term._cosOmega;
            return BiquadRaw{ ( 1.0 - cosOmega ) * 0.5, 1.0 - cosOmega, ( 1.0 - cosOmega ) * 0.5, 1.0 + term._alpha, -2.0 * cosOmega, 1.0 - term._alpha };
        }

        BiquadRaw makeHighPass( const BiquadTerm& term )
        {
            const float64 cosOmega = term._cosOmega;
            return BiquadRaw{ ( 1.0 + cosOmega ) * 0.5, -( 1.0 + cosOmega ), ( 1.0 + cosOmega ) * 0.5, 1.0 + term._alpha, -2.0 * cosOmega, 1.0 - term._alpha };
        }

        BiquadRaw makeBandPass( const BiquadTerm& term )
        {
            return BiquadRaw{ term._alpha, 0.0, -term._alpha, 1.0 + term._alpha, -2.0 * term._cosOmega, 1.0 - term._alpha };
        }

        BiquadRaw makePeaking( const BiquadTerm& term )
        {
            const float64 alpha     = term._alpha;
            const float64 amplitude = term._amplitude;
            return BiquadRaw{ 1.0 + alpha * amplitude, -2.0 * term._cosOmega, 1.0 - alpha * amplitude, 1.0 + alpha / amplitude, -2.0 * term._cosOmega, 1.0 - alpha / amplitude };
        }

        BiquadRaw makeLowShelf( const BiquadTerm& term )
        {
            const float64 cosOmega      = term._cosOmega;
            const float64 amplitude     = term._amplitude;
            const float64 twoSqrtAAlpha = 2.0 * MathUtil::sqrt( amplitude ) * term._alpha;
            return BiquadRaw{
                amplitude * ( ( amplitude + 1.0 ) - ( amplitude - 1.0 ) * cosOmega + twoSqrtAAlpha ),
                2.0 * amplitude * ( ( amplitude - 1.0 ) - ( amplitude + 1.0 ) * cosOmega ),
                amplitude * ( ( amplitude + 1.0 ) - ( amplitude - 1.0 ) * cosOmega - twoSqrtAAlpha ),
                ( amplitude + 1.0 ) + ( amplitude - 1.0 ) * cosOmega + twoSqrtAAlpha,
                -2.0 * ( ( amplitude - 1.0 ) + ( amplitude + 1.0 ) * cosOmega ),
                ( amplitude + 1.0 ) + ( amplitude - 1.0 ) * cosOmega - twoSqrtAAlpha,
            };
        }

        BiquadRaw makeHighShelf( const BiquadTerm& term )
        {
            const float64 cosOmega      = term._cosOmega;
            const float64 amplitude     = term._amplitude;
            const float64 twoSqrtAAlpha = 2.0 * MathUtil::sqrt( amplitude ) * term._alpha;
            return BiquadRaw{
                amplitude * ( ( amplitude + 1.0 ) + ( amplitude - 1.0 ) * cosOmega + twoSqrtAAlpha ),
                -2.0 * amplitude * ( ( amplitude - 1.0 ) + ( amplitude + 1.0 ) * cosOmega ),
                amplitude * ( ( amplitude + 1.0 ) + ( amplitude - 1.0 ) * cosOmega - twoSqrtAAlpha ),
                ( amplitude + 1.0 ) - ( amplitude - 1.0 ) * cosOmega + twoSqrtAAlpha,
                2.0 * ( ( amplitude - 1.0 ) - ( amplitude + 1.0 ) * cosOmega ),
                ( amplitude + 1.0 ) - ( amplitude - 1.0 ) * cosOmega - twoSqrtAAlpha,
            };
        }

        using BiquadFormula = BiquadRaw ( * )( const BiquadTerm& );

        constexpr auto kBiquadFormulas = EnumArray<AudioBiquadType, BiquadFormula>::makeKeyed( {
            {  AudioBiquadType::LowPass,   &makeLowPass},
            { AudioBiquadType::HighPass,  &makeHighPass},
            { AudioBiquadType::BandPass,  &makeBandPass},
            {  AudioBiquadType::Peaking,   &makePeaking},
            { AudioBiquadType::LowShelf,  &makeLowShelf},
            {AudioBiquadType::HighShelf, &makeHighShelf},
        } );
    } // namespace

    AudioBiquadCoefficients AudioBiquadCoefficients::make( AudioBiquadType type, float32 frequencyHz, float32 q, float32 gainDb, float32 sampleRate )
    {
        const float64 nyquist   = static_cast<float64>( sampleRate ) * 0.5;
        const float64 frequency = MathUtil::clamp( static_cast<float64>( frequencyHz ), 1.0, nyquist * kMaxFrequencyRatio );
        const float64 safeQ     = MathUtil::max( static_cast<float64>( q ), kMinQ );
        const float64 omega     = 2.0 * MathUtil::kPi64 * frequency / static_cast<float64>( sampleRate );
        const float64 sinOmega  = MathUtil::sin( omega );
        const float64 cosOmega  = MathUtil::cos( omega );
        const float64 alpha     = sinOmega / ( 2.0 * safeQ );
        const float64 amplitude = MathUtil::pow( static_cast<float64>( AudioMath::kDecibelBase ), static_cast<float64>( gainDb ) / kShelfGainDbDivisor );

        const BiquadRaw raw = kBiquadFormulas[type]( BiquadTerm{ cosOmega, alpha, amplitude } );

        AudioBiquadCoefficients coefficients;
        coefficients._b0 = static_cast<float32>( raw._b0 / raw._a0 );
        coefficients._b1 = static_cast<float32>( raw._b1 / raw._a0 );
        coefficients._b2 = static_cast<float32>( raw._b2 / raw._a0 );
        coefficients._a1 = static_cast<float32>( raw._a1 / raw._a0 );
        coefficients._a2 = static_cast<float32>( raw._a2 / raw._a0 );
        return coefficients;
    }

    float32 AudioBiquadCoefficients::computeMagnitude( float32 frequencyHz, float32 sampleRate ) const
    {
        // H(z) = (b0 + b1 z⁻¹ + b2 z⁻²) / (1 + a1 z⁻¹ + a2 z⁻²), z = e^{jω}.
        const float64 omega         = 2.0 * MathUtil::kPi64 * static_cast<float64>( frequencyHz ) / static_cast<float64>( sampleRate );
        const float64 cos1          = MathUtil::cos( omega );
        const float64 sin1          = MathUtil::sin( omega );
        const float64 cos2          = MathUtil::cos( 2.0 * omega );
        const float64 sin2          = MathUtil::sin( 2.0 * omega );
        const float64 numeratorReal = static_cast<float64>( _b0 ) + static_cast<float64>( _b1 ) * cos1 + static_cast<float64>( _b2 ) * cos2;
        const float64 numeratorImag = -( static_cast<float64>( _b1 ) * sin1 + static_cast<float64>( _b2 ) * sin2 );
        const float64 denomReal     = 1.0 + static_cast<float64>( _a1 ) * cos1 + static_cast<float64>( _a2 ) * cos2;
        const float64 denomImag     = -( static_cast<float64>( _a1 ) * sin1 + static_cast<float64>( _a2 ) * sin2 );
        const float64 numerator     = MathUtil::sqrt( numeratorReal * numeratorReal + numeratorImag * numeratorImag );
        const float64 denominator   = MathUtil::sqrt( denomReal * denomReal + denomImag * denomImag );
        return denominator <= 0.0 ? 0.0f : static_cast<float32>( numerator / denominator );
    }

    void AudioBiquadFilter::reset()
    {
        for ( uint32 channel = 0; channel < AudioChannelLayoutInfo::kMaxChannelCount; ++channel )
        {
            _state1Array[channel] = 0.0f;
            _state2Array[channel] = 0.0f;
        }
    }

    void AudioBiquadFilter::process( const AudioBlockView& block )
    {
        SW_ASSERT( block._channelCount <= AudioChannelLayoutInfo::kMaxChannelCount );
        const AudioBiquadCoefficients coefficients = _coefficients;
        for ( uint32 channel = 0; channel < block._channelCount; ++channel )
        {
            float32  state1   = _state1Array[channel];
            float32  state2   = _state2Array[channel];
            float32* pChannel = block.getChannel( channel );
            for ( uint32 frameIndex = 0; frameIndex < block._frameCount; ++frameIndex )
            {
                float32&      sample = pChannel[frameIndex];
                const float32 input  = sample;
                const float32 output = coefficients._b0 * input + state1;
                state1               = coefficients._b1 * input - coefficients._a1 * output + state2;
                state2               = coefficients._b2 * input - coefficients._a2 * output;
                sample               = output;
            }
            // 아주 작은 값(디노멀)이 남아 CPU 를 잡아먹지 않게 0 으로 민다.
            _state1Array[channel] = MathUtil::abs( state1 ) < AudioMath::kMinFilterState ? 0.0f : state1;
            _state2Array[channel] = MathUtil::abs( state2 ) < AudioMath::kMinFilterState ? 0.0f : state2;
        }
    }
} // namespace sw
