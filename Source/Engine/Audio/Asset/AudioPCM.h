/**
 * @file AudioPCM.h
 * @brief 소리 파일 바이트(WAV, OGG Vorbis)를 재생할 PCM 으로 디코드하는, 플랫폼 공통 디코더입니다.
 * @details 바이트에서 바로 디코드하므로 팩 안의 파일도 읽을 수 있다. 재생 백엔드(XAudio2 등)는 결과의 형식 필드를 자기 형식 구조체로 옮기기만 하면 된다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ReadLimits.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct SW_API AudioPCM
     * @brief 디코드한 소리 하나입니다. 샘플은 채널이 교차된(interleaved) 리틀 엔디언이고, 채널 순서는 WAV 순서(채널 마스크 비트 오름차순)입니다.
     * @details 마스크가 0 인 3 채널 이상은 마스크 비트 순서로 아래부터 채운 배치로 읽습니다(`AudioDownmix::tryMakeForWaveMask`).
     */
    REFLECT( DevReflect )
    struct SW_API AudioPCM
    {
        REFLECT_BODY( DevReflect );
        vector<uint8>          _listData;
        uint32                 _sampleRate{ 0 };
        uint32                 _channelMask{ 0 }; ///< 확장형일 때 스피커 배치(0 = 정하지 않음)
        uint16                 _channelCount{ 0 };
        uint16                 _bitsPerSample{ 0 };
        uint16                 _validBitsPerSample{ 0 }; ///< 확장형일 때 유효 비트 수다.
        uint8                  _bFloat      : 1;         ///< 샘플이 IEEE float 다(아니면 정수 PCM)
        uint8                  _bExtensible : 1;         ///< 원본이 확장형(WAVE_FORMAT_EXTENSIBLE)이었다. 재생 형식도 확장형으로 넘긴다.
        [[maybe_unused]] uint8 _reserved    : 6;

        AudioPCM()
            : _bFloat{ SW_FALSE }
            , _bExtensible{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /**
         * @brief 클립 하나를 통째로 풀 때의 상한입니다. 바이트는 16 비트 스테레오 48 kHz 로 약 46 분이고, 개수는 프레임 수(`AudioClipData` 의 uint32)이며, 중첩은 없다.
         * @details 압축 파일은 작아도 풀면 수 GB 가 될 수 있어 디코드 루프가 붙이기 전에 `allowsAppendedBytes` 로 본다. 긴 소리는 통째로 풀지 않고 스트리밍한다(`AudioStreamSource`, 언리얼 Stream Caching 자리).
         */
        static constexpr ReadLimits kDecodeLimits{ std::numeric_limits<uint32>::max(), uint64{ 512 } << 20, 0 };

        uint16 getBlockAlign() const { return static_cast<uint16>( _channelCount * ( _bitsPerSample / 8u ) ); }

        /** @brief 16 비트 정수 샘플의 크기(2^15)입니다. 나누면 [-1, 1) 이 된다. */
        static constexpr float32 kInt16SampleScale = 32768.0f;

        /** @brief 16 비트 정수 샘플을 [-1, 1) float 로 바꿉니다. */
        static float32 toFloatSample( int16 sample ) { return static_cast<float32>( sample ) / kInt16SampleScale; }
        /** @brief float 샘플을 16 비트 정수로 반올림합니다(범위 밖은 자른다). `toFloatSample` 이 낸 값은 원래 정수로 돌아온다. */
        static int16 toInt16Sample( float32 sample )
        {
            return MathUtil::roundToIntClamped<int16>( sample * kInt16SampleScale, std::numeric_limits<int16>::min(), std::numeric_limits<int16>::max() );
        }

        /** @brief 리틀 엔디언 16 비트 정수 샘플 하나를 [-1, 1) float 로 읽습니다. 클립 풀기와 WAV 스트리밍이 같이 쓴다. */
        static float32 readSampleInt16( const uint8* pSample )
        {
            return toFloatSample( static_cast<int16>( static_cast<uint16>( pSample[0] ) | ( static_cast<uint16>( pSample[1] ) << 8 ) ) );
        }

        /**
         * @brief WAV 의 형식과 `data` 청크 위치만 읽습니다(샘플을 복사하지 않습니다). @p outFormat 의 `_listData` 는 비어 있습니다.
         * @details 스트리밍이 바이트 안의 샘플 자리를 바로 읽으려고 씁니다. `decodeWAV` 가 같은 코드를 씁니다.
         */
        [[nodiscard]] static bool parseWAVLayout( const uint8* pBytes, size_t byteCount, AudioPCM& outFormat, size_t& outDataOffset, uint32& outDataSize );
        /** @brief @p path 의 확장자로 디코더를 고릅니다. 다루지 않는 확장자면 false 입니다. */
        [[nodiscard]] static bool decode( string_view path, const uint8* pBytes, size_t byteCount, AudioPCM& outPCM );
        /**
         * @brief float32 교차 샘플 @p frameCount 프레임 × @p channelCount 채널을 WAV(`WAVE_FORMAT_EXTENSIBLE`, IEEE float, 채널 마스크 포함) 바이트로 @p outBytes 에 씁니다(이전 내용은 지웁니다).
         * @details `decodeWAV` 가 그대로 읽습니다. 오프라인 렌더 덤프(`Dev/Tools/Client/Audio/AudioDumpSubsystem.cpp`)와 테스트가 다채널 출력을 파일로 남겨 분석할 때 씁니다. 형식 상수는 디코더와 같은 정의를 씁니다.
         */
        static void encodeWAVFloat32( const float32* pInterleaved, uint32 frameCount, uint32 channelCount, uint32 channelMask, uint32 sampleRate, vector<uint8>& outBytes );

    private:
        // 형식마다 하나씩 두고 확장자로 고르는 디코더입니다. 실패하면 false 를 반환하고 @p outPCM 은 건드리지 않습니다.
        /** @brief RIFF WAV 의 PCM 과 IEEE float(확장형 포함)를 읽습니다. ADPCM 같은 압축 WAV 는 false 를 반환합니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool decodeWAV( const uint8* pBytes, size_t byteCount, AudioPCM& outPCM );
    };
    // 8 비트 모노(프레임당 1 바이트)라도 바이트 상한 안의 PCM 은 프레임 수 상한 안이다 — `AudioClipData::convertPCM` 이 바이트만 본다.
    static_assert( AudioPCM::kDecodeLimits._maxByteCount <= AudioPCM::kDecodeLimits._maxCount, "decoded PCM within the byte limit must fit a uint32 frame count" );
} // namespace sw
