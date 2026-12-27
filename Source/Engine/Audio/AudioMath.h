/**
 * @file AudioMath.h
 * @brief 오디오 엔진이 함께 쓰는 기본 정의입니다. 출력 형식 상수, 식별자, dB 변환, 결정적 난수를 담습니다.
 * @details 믹서의 샘플레이트는 48 kHz 고정, 샘플은 float32, 채널 수는 `AudioChannelLayout` 이 정한다. 블록 안은 채널별 평면(`AudioBlockBuffer.h`)이고
 *          교차(interleaved)는 장치 경계와 클립에만 남는다. 클립은 읽을 때 float 로 풀고, 재생할 때 피치와 함께
 *          선형 보간으로 리샘플한다. 블록(`AudioBlockView::kBlockFrameCount`) 단위로 명령, 파라미터, 공간화, 보이스 제한을 갱신하고, 블록 안에서는 샘플마다
 *          게인을 램프한다(지퍼 잡음이 없다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"

namespace sw
{
    /** @brief 소리를 내는 에미터(게임 오브젝트)의 id 입니다. 0 은 "에미터 없음"이며 2D(공간화 없음)로 재생합니다. */
    using AudioEmitterID = TypedID<struct AudioEmitterIDTag, uint64>;

    /**
     * @struct AudioMath
     * @brief dB, 선형 게인, 반음 변환입니다. dB 바닥(`kSilenceDb`) 아래는 게인 0 입니다.
     */
    struct AudioMath
    {
        static constexpr float32 kSemitonesPerOctave = 12.0f;
        static constexpr float32 kHighPassOpenHz     = 10.0f;  ///< 하이패스가 열렸다고 보는 주파수
        static constexpr float32 kMinFilterState     = 1e-20f; ///< 이보다 작은 필터 상태는 0 으로 민다(디노멀이 CPU 를 잡지 않게)

        /** @brief "들리지 않음" 으로 보는 dB 바닥입니다. 이 아래는 0 으로 다룹니다. */
        static constexpr float32 kSilenceDb = -96.0f;
        /** @brief 필터 컷오프의 위 끝(Hz)입니다. 이 이상이면 필터를 건너뜁니다. */
        static constexpr float32 kFilterOpenHz = 20000.0f;
        /** @brief dB 눈금의 밑입니다(진폭 비 = 밑^(dB / `kAmplitudeDbScale`)). */
        static constexpr float32 kDecibelBase = 10.0f;
        /** @brief 진폭이 열 배가 될 때의 dB 입니다(진폭 비의 20·log10). */
        static constexpr float32 kAmplitudeDbScale = 20.0f;

        /** @brief dB 를 선형 게인으로 바꿉니다. 바닥 이하는 0 입니다. */
        static SW_INLINE float32 dbToLinear( float32 decibel )
        {
            if ( decibel <= AudioMath::kSilenceDb )
                return 0.0f;
            return MathUtil::pow( kDecibelBase, decibel / kAmplitudeDbScale );
        }

        /** @brief 선형 게인을 dB 로 바꿉니다. 0 이하는 바닥 값입니다. */
        static SW_INLINE float32 linearToDb( float32 gain )
        {
            if ( gain <= 0.0f )
                return AudioMath::kSilenceDb;
            // 20·log10(g) = (20 / ln 10)·ln(g)
            constexpr float32 kDbPerNeper = 8.68588964f;
            const float32     decibel     = kDbPerNeper * MathUtil::log( gain );
            return decibel < AudioMath::kSilenceDb ? AudioMath::kSilenceDb : decibel;
        }

        /** @brief 반음 수를 재생 속도 비로 바꿉니다(12 반음 = 2 배). */
        static SW_INLINE float32 semitonesToRatio( float32 semitones ) { return MathUtil::pow( 2.0f, semitones / kSemitonesPerOctave ); }

        /** @brief 두 주파수 사이를 로그 축에서 보간합니다(필터 컷오프 블렌드용). @p t 는 [0, 1] 로 묶습니다. */
        static SW_INLINE float32 lerpFrequency( float32 fromHz, float32 toHz, float32 t )
        {
            const float32 clamped  = MathUtil::saturate( t );
            const float32 safeFrom = fromHz < 1.0f ? 1.0f : fromHz;
            const float32 safeTo   = toHz < 1.0f ? 1.0f : toHz;
            return safeFrom * MathUtil::pow( safeTo / safeFrom, clamped );
        }
    };
} // namespace sw
