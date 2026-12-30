/**
 * @file IMicrophoneBackend.h
 * @brief 녹음 장치 하나를 OS 마다 여는 `IMicrophoneBackend` 와, 한 번의 읽기에서 모으는 `MicrophoneSampleSum` 을 선언합니다.
 * @details 구현은 OS 폴더에 하나씩 있다(`Windows/` waveIn · `Linux/` ALSA · `Android/` AAudio · `Web/` getUserMedia). 동의 확인과 세기는 `MicrophoneDevice` 가 맡는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    /** @struct MicrophoneSampleSum @brief 읽기 한 번에 들어온 표본의 제곱 합과 수입니다. */
    struct MicrophoneSampleSum
    {
        vector<int16>* _pOutListSample{ nullptr }; ///< 주면 읽은 표본을 끝에 붙인다(빌림)
        float32        _squareSum{ 0.0f };         ///< 최대 진폭을 1 로 본 표본의 제곱 합
        uint32         _count{ 0 };

        /** @brief 읽은 표본을 더합니다. */
        void add( const int16* pSample, uint32 sampleCount );
    };

    /** @class IMicrophoneBackend @brief 기본 녹음 장치의 OS 구현입니다. 16 kHz 모노 16 비트로 열고, 콜백 · 스레드 없이 `poll` 로 읽습니다. */
    class IMicrophoneBackend
    {
    public:
        static constexpr uint32 kSampleRate   = 16000;
        static constexpr uint32 kBlockSamples = kSampleRate / 20; ///< 50 ms
        static constexpr uint32 kBlockCount   = 4;
        static constexpr uint16 kChannelCount = 1;

        virtual ~IMicrophoneBackend() = default;

        /** @brief 지금 플랫폼의 구현을 만듭니다(정의는 OS 폴더에 하나씩). */
        static unique_ptr<IMicrophoneBackend> createPlatformBackend();

        /** @brief 장치를 엽니다. 닫혀 있을 때만 부릅니다. 장치 · OS 권한이 없으면 false 입니다. */
        [[nodiscard]] virtual bool open() = 0;
        /** @brief 닫고, 녹음한 표본을 메모리에 남기지 않습니다. 닫혀 있으면 아무것도 하지 않습니다. */
        virtual void close()        = 0;
        virtual bool isOpen() const = 0;
        /** @brief 지난 호출 뒤에 들어온 표본을 녹음 순서대로 @p inoutSum 에 더합니다. 장치가 빠졌으면 스스로 닫습니다. */
        virtual void poll( MicrophoneSampleSum& inoutSum ) = 0;
    };
} // namespace sw
