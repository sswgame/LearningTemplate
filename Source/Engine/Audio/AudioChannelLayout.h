/**
 * @file AudioChannelLayout.h
 * @brief 믹서 출력의 스피커 구성(채널 집합)과 채널 수, 그리고 사용자가 고르는 스피커 모드입니다.
 * @details 채널 수는 이 형식에서만 나온다. 믹서 · 엔진 · 장치 경계는 상수 대신 `AudioChannelLayout` 을 받아 `AudioChannelLayoutInfo::getChannelCount` 로 센다.
 *          채널 순서는 FL FR FC LFE BL BR SL SR 의 앞부분이다(스테레오 FL FR, 5.1 FL FR FC LFE BL BR, 7.1 은 뒤에 SL SR). WAV 의 채널 마스크 순서와 같아서
 *          장치(`WAVEFORMATEXTENSIBLE`)와 덤프 파일에 그대로 넘긴다.
 *          레이아웃은 장치를 닫은 뒤에만 바꾼다. 최대 채널 수(`AudioChannelLayoutInfo::kMaxChannelCount`)보다 큰 구성(7.1.4, 앰비소닉)은 다루지 않는다.
 *          레이아웃의 기준은 장치 협상과 사용자 설정(`audio.speakerMode` → `AudioSpeakerMode`)이다. 믹서 그래프 데이터는 채널 중립이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 출력 스피커 구성입니다. */
    ENUM()
    enum class AudioChannelLayout : uint8
    {
        Stereo,
        Surround51,
        Surround71,
        Binaural, ///< 헤드폰 두 채널(FL FR)이다. 채널 집합은 스테레오와 같고, 3D 모노 소리를 HRTF(`AudioBinauralFilter`)로 낸다.
        Count,    ///< 배치 수(채널 표 크기)
    };

    /**
     * @brief 사용자 설정이 고르는 스피커 모드입니다(`audio.speakerMode`). 글은 설정 값이고 `Data` 는 그 모드가 여는 레이아웃이다(`Auto` 는 장치에서 고르지 못할 때의 것).
     * @details `Auto` 는 장치의 채널 마스크를 따르는 선언된 모드다(장치가 없으면 스테레오). 명시값은 장치가 그만큼의 채널을 갖지 않으면 오류로 멈추며, 몰래 낮추지 않는다.
     *          헤드폰은 장치가 알려 주지 않으므로 `Auto` 가 고르지 않는다. 사용자가 `Headphones` 를 골라야 바이노럴(`AudioChannelLayout::Binaural`)이 된다.
     */
    ENUM( Data = "AudioChannelLayout" )
    enum class AudioSpeakerMode : uint8
    {
        Auto       ENUMERATOR( Text = "auto", Data = AudioChannelLayout::Stereo ),
        Stereo     ENUMERATOR( Text = "stereo", Data = AudioChannelLayout::Stereo ),
        Surround51 ENUMERATOR( Text = "surround51", Data = AudioChannelLayout::Surround51 ),
        Surround71 ENUMERATOR( Text = "surround71", Data = AudioChannelLayout::Surround71 ),
        Headphones ENUMERATOR( Text = "headphones", Data = AudioChannelLayout::Binaural ),
        Count,
    };

    /**
     * @brief 레이아웃 하나의 채널 수(LFE 포함) · WAV 채널 마스크(장치 형식과 덤프 파일) · 패닝 링입니다. 레이아웃마다의 값은 `Of` 특수화 하나다.
     * @details 레이아웃 값으로 묻는 채널 수 · 마스크 · LFE 도 이 형식의 정적 함수다. 표가 이 형식 뒤에 있어 몸통은 표 뒤에 둔다.
     */
    struct AudioChannelLayoutInfo
    {
        /** @brief 지원하는 가장 많은 출력 채널 수입니다(7.1). */
        static constexpr uint32 kMaxChannelCount = 8;
        /** @brief 스테레오의 채널 수입니다. 스테레오 클립과 앞 두 채널(FL FR) 패닝이 씁니다. */
        static constexpr uint32 kStereoChannelCount = 2;
        /** @brief 5.1 · 7.1 에서 LFE 채널의 번호입니다(FL FR FC 다음). 패너와 이펙트는 이 채널을 직접 패닝하거나 리버브에 넣지 않습니다. */
        static constexpr uint32 kLfeChannelIndex = 3;

        /** @brief WAV 채널 마스크의 비트입니다(`SPEAKER_*` 와 같은 값). */
        static constexpr uint32 kSpeakerFrontLeft          = 0x1;
        static constexpr uint32 kSpeakerFrontRight         = 0x2;
        static constexpr uint32 kSpeakerFrontCenter        = 0x4;
        static constexpr uint32 kSpeakerLowFrequency       = 0x8;
        static constexpr uint32 kSpeakerBackLeft           = 0x10;
        static constexpr uint32 kSpeakerBackRight          = 0x20;
        static constexpr uint32 kSpeakerFrontLeftOfCenter  = 0x40;
        static constexpr uint32 kSpeakerFrontRightOfCenter = 0x80;
        static constexpr uint32 kSpeakerBackCenter         = 0x100;
        static constexpr uint32 kSpeakerSideLeft           = 0x200;
        static constexpr uint32 kSpeakerSideRight          = 0x400;

        static constexpr uint32 kStereoMask     = kSpeakerFrontLeft | kSpeakerFrontRight;
        static constexpr uint32 kSurround51Mask = kStereoMask | kSpeakerFrontCenter | kSpeakerLowFrequency | kSpeakerBackLeft | kSpeakerBackRight;

        /** @brief 패닝 링 위의 스피커 하나입니다. 방위는 앞 0, 오른쪽 +(도)입니다. */
        struct Speaker
        {
            uint32  _channelIndex;
            float32 _azimuthDegrees;
        };

        /** @brief 레이아웃 하나의 값입니다. 레이아웃을 더하면 열거자와 이 특수화 하나이고, 빠지면 컴파일되지 않는다. */
        template <AudioChannelLayout kLayout>
        struct Of;

        const Speaker* _pRing; ///< 방위 오름차순. LFE 는 들지 않는다. 두 채널 레이아웃은 없다(스테레오 법칙으로 패닝한다)
        uint32         _ringCount;
        uint32         _channelCount;
        uint32         _channelMask;

        /** @brief 레이아웃의 값 줄입니다. */
        [[nodiscard]] static constexpr const AudioChannelLayoutInfo& find( AudioChannelLayout layout );
        /** @brief 레이아웃의 채널 수입니다(LFE 포함). */
        [[nodiscard]] static constexpr uint32 getChannelCount( AudioChannelLayout layout );
        /** @brief 레이아웃의 WAV 채널 마스크입니다(장치 형식과 덤프 파일). */
        [[nodiscard]] static constexpr uint32 getChannelMask( AudioChannelLayout layout );
        /** @brief 레이아웃에 LFE 채널이 있는지입니다. 있으면 번호는 `kLfeChannelIndex` 입니다. */
        [[nodiscard]] static constexpr bool hasLfe( AudioChannelLayout layout );
        /** @brief 채널 @p channelIndex 가 레이아웃의 LFE 채널인지입니다(패너 · 리버브가 그 채널을 건너뛴다). */
        [[nodiscard]] static constexpr bool isLfeChannel( AudioChannelLayout layout, uint32 channelIndex );
        /** @brief 레이아웃에서 LFE 를 뺀 채널 수입니다(패너의 퍼짐과 리버브 입력 정규화). */
        [[nodiscard]] static constexpr uint32 getFullRangeChannelCount( AudioChannelLayout layout );

    private:
        // 자기 형식을 줄로 가진 표라 클래스 안에서는 선언만 하고, 아래에서 constexpr 로 정의한다.
        static const EnumArray<AudioChannelLayout, AudioChannelLayoutInfo> kArrChannelRow;
    };

    template <>
    struct AudioChannelLayoutInfo::Of<AudioChannelLayout::Stereo>
    {
        static constexpr AudioChannelLayoutInfo make() { return { nullptr, 0, kStereoChannelCount, kStereoMask }; }
    };

    template <>
    struct AudioChannelLayoutInfo::Of<AudioChannelLayout::Surround51>
    {
        static constexpr uint32 kChannelCount = 6;
        /** @brief ITU-R BS.775 의 5.1 자리입니다. */
        static constexpr Speaker kArrRing[] = {
            {4, -110.0f},
            {0,  -30.0f},
            {2,    0.0f},
            {1,   30.0f},
            {5,  110.0f},
        };

        static constexpr AudioChannelLayoutInfo make() { return { kArrRing, SW_COUNT_OF( kArrRing ), kChannelCount, kSurround51Mask }; }
    };

    template <>
    struct AudioChannelLayoutInfo::Of<AudioChannelLayout::Surround71>
    {
        /** @brief ITU-R BS.775 의 7.1 자리입니다(옆 ±90 · 뒤 ±150). */
        static constexpr Speaker kArrRing[] = {
            {4, -150.0f},
            {6,  -90.0f},
            {0,  -30.0f},
            {2,    0.0f},
            {1,   30.0f},
            {7,   90.0f},
            {5,  150.0f},
        };

        static constexpr AudioChannelLayoutInfo make() { return { kArrRing, SW_COUNT_OF( kArrRing ), kMaxChannelCount, kSurround51Mask | kSpeakerSideLeft | kSpeakerSideRight }; }
    };

    template <>
    struct AudioChannelLayoutInfo::Of<AudioChannelLayout::Binaural>
    {
        static constexpr AudioChannelLayoutInfo make() { return { nullptr, 0, kStereoChannelCount, kStereoMask }; }
    };

    inline constexpr EnumArray<AudioChannelLayout, AudioChannelLayoutInfo> AudioChannelLayoutInfo::kArrChannelRow =
        EnumArray<AudioChannelLayout, AudioChannelLayoutInfo>::makeEach( []( auto key )
    { return AudioChannelLayoutInfo::Of<decltype( key )::value>::make(); } );

    constexpr const AudioChannelLayoutInfo& AudioChannelLayoutInfo::find( AudioChannelLayout layout )
    {
        return kArrChannelRow[layout];
    }

    constexpr uint32 AudioChannelLayoutInfo::getChannelCount( AudioChannelLayout layout )
    {
        return layout < AudioChannelLayout::Count ? kArrChannelRow[layout]._channelCount : 0;
    }

    constexpr uint32 AudioChannelLayoutInfo::getChannelMask( AudioChannelLayout layout )
    {
        return layout < AudioChannelLayout::Count ? kArrChannelRow[layout]._channelMask : 0;
    }

    constexpr bool AudioChannelLayoutInfo::hasLfe( AudioChannelLayout layout )
    {
        return ( getChannelMask( layout ) & kSpeakerLowFrequency ) != 0;
    }

    constexpr bool AudioChannelLayoutInfo::isLfeChannel( AudioChannelLayout layout, uint32 channelIndex )
    {
        return hasLfe( layout ) && channelIndex == kLfeChannelIndex;
    }

    constexpr uint32 AudioChannelLayoutInfo::getFullRangeChannelCount( AudioChannelLayout layout )
    {
        return getChannelCount( layout ) - ( hasLfe( layout ) ? 1u : 0u );
    }
} // namespace sw
