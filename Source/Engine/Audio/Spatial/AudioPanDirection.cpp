#include "pch.h"

#include "Engine/Audio/Spatial/AudioPanDirection.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        struct AudioPanDirectionInternal
        {
            /** @brief 등전력 스테레오 법칙을 앞 두 채널에 씁니다. */
            static void computeFrontStereo( float32 pan, float32 ( &outArrGain )[AudioChannelLayoutInfo::kMaxChannelCount] )
            {
                // 등전력: θ = (pan + 1)/2 · π/2, L = cos θ, R = sin θ.
                const float32 theta = ( MathUtil::clamp( pan, -1.0f, 1.0f ) + 1.0f ) * MathUtil::kHalfPi * 0.5f;
                outArrGain[0]       = MathUtil::cos( theta );
                outArrGain[1]       = MathUtil::sin( theta );
            }

            /** @brief 방위 @p azimuth(라디안)가 놓인 두 스피커 사이를 등전력으로 나눕니다(점 음원). */
            static void computeRing( const AudioChannelLayoutInfo& layoutInfo, float32 azimuth, float32 ( &outArrGain )[AudioChannelLayoutInfo::kMaxChannelCount] )
            {
                const AudioChannelLayoutInfo::Speaker* const pRing     = layoutInfo._pRing;
                const size_t                                 ringCount = layoutInfo._ringCount;
                // 마지막 스피커에서 첫 스피커로 넘어가는 쌍(뒤쪽)이 기본이고, 그 사이에 있으면 안쪽 쌍을 고른다.
                size_t  lowerIndex = ringCount - 1;
                size_t  upperIndex = 0;
                float32 lower      = pRing[ringCount - 1]._azimuthDegrees * MathUtil::kDegreeToRadian;
                float32 span       = pRing[0]._azimuthDegrees * MathUtil::kDegreeToRadian + MathUtil::kTwoPi - lower;
                for ( size_t ringIndex = 0; ringIndex + 1 < ringCount; ++ringIndex )
                {
                    const float32 from        = pRing[ringIndex]._azimuthDegrees * MathUtil::kDegreeToRadian;
                    const float32 to          = pRing[ringIndex + 1]._azimuthDegrees * MathUtil::kDegreeToRadian;
                    const bool    bInsidePair = from <= azimuth && azimuth < to;
                    if ( bInsidePair )
                    {
                        lowerIndex = ringIndex;
                        upperIndex = ringIndex + 1;
                        lower      = from;
                        span       = to - from;
                        break;
                    }
                }
                const float32 offset                        = MathUtil::repeat( azimuth - lower, MathUtil::kTwoPi );
                const float32 t                             = MathUtil::saturate( offset / span );
                outArrGain[pRing[lowerIndex]._channelIndex] = MathUtil::cos( t * MathUtil::kHalfPi );
                outArrGain[pRing[upperIndex]._channelIndex] = MathUtil::sin( t * MathUtil::kHalfPi );
            }
        };
    } // namespace

    AudioPanDirection AudioPanDirection::makeStereoPan( float32 pan )
    {
        AudioPanDirection direction;
        direction._right = MathUtil::clamp( pan, -1.0f, 1.0f );
        direction._front = 0.0f;
        direction._mode  = AudioPanMode::FrontStereo;
        return direction;
    }

    void AudioPanDirection::addPan( float32 pan )
    {
        _right                 = MathUtil::clamp( _right + pan, -1.0f, 1.0f );
        const float32 frontMax = MathUtil::sqrt( MathUtil::max( 0.0f, 1.0f - _right * _right ) );
        _front                 = MathUtil::clamp( _front, -frontMax, frontMax );
    }

    void AudioPanDirection::computeGains( AudioChannelLayout layout, const AudioPanDirection& direction, float32 ( &outArrGain )[AudioChannelLayoutInfo::kMaxChannelCount] )
    {
        for ( float32& gain : outArrGain )
        {
            gain = 0.0f;
        }
        // 바이노럴의 3D 모노 소리는 보이스의 HRTF 상태(`AudioBinauralFilter`)가 낸다. 이 상태 없는 패너는 두 채널 레이아웃을 모두 스테레오 법칙으로 답한다.
        const bool bTwoChannel  = AudioChannelLayoutInfo::getChannelCount( layout ) == AudioChannelLayoutInfo::kStereoChannelCount;
        const bool bFrontStereo = bTwoChannel || direction._mode == AudioPanMode::FrontStereo;
        if ( bFrontStereo )
        {
            AudioPanDirectionInternal::computeFrontStereo( direction._right, outArrGain );
            return;
        }

        float32       arrPoint[AudioChannelLayoutInfo::kMaxChannelCount]{};
        const float32 azimuth = MathUtil::atan2( direction._right, direction._front );
        AudioPanDirectionInternal::computeRing( AudioChannelLayoutInfo::find( layout ), azimuth, arrPoint );

        // 퍼짐: 점 게인과 균등 게인을 전력으로 섞는다. 합 전력은 L² + (1 − L²) = 1 이다.
        const float32 focusPower   = MathUtil::saturate( direction._right * direction._right + direction._front * direction._front );
        const uint32  channelCount = AudioChannelLayoutInfo::getChannelCount( layout );
        const float32 uniformPower = ( 1.0f - focusPower ) / static_cast<float32>( AudioChannelLayoutInfo::getFullRangeChannelCount( layout ) );
        for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
        {
            if ( AudioChannelLayoutInfo::isLfeChannel( layout, channelIndex ) )
                continue;
            outArrGain[channelIndex] = MathUtil::sqrt( focusPower * arrPoint[channelIndex] * arrPoint[channelIndex] + uniformPower );
        }
    }
} // namespace sw
