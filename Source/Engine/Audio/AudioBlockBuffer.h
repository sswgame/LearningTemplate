/**
 * @file AudioBlockBuffer.h
 * @brief 블록 하나의 오디오를 담는 평면(planar) 형식입니다. 채널마다 `AudioBlockView::kBlockFrameCount` 프레임이 연속으로 놓이고, 채널 수를 형식이 싣습니다.
 * @details 버스 입력, 보이스 작업 버퍼, 믹서 출력이 모두 이 형식이다. 채널별 램프 · 피크 · 이펙트 상태가 채널 수에 상관없이 같은 루프가 된다.
 *          인터리브는 장치 경계(`AudioEngine::render`)와 클립 읽기에만 남는다. 같은 블록에서 채널 `channelIndex` 의 시작은
 *          `channelIndex * AudioBlockView::kBlockFrameCount` 이므로 블록 길이(`_frameCount`)가 짧아도 채널 간격은 변하지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/AudioMath.h"

namespace sw
{
    /**
     * @struct AudioBlockView
     * @brief 평면 블록을 가리키는 값입니다(소유하지 않습니다). 복사해서 넘기는 값 형식입니다.
     */
    struct AudioBlockView
    {
        /** @brief 믹서 출력 샘플레이트(Hz)입니다. 장치도 이 샘플레이트로 엽니다. */
        static constexpr uint32 kSampleRate = 48000;
        /** @brief 1 ms 의 샘플 수(48)입니다. 밀리초 매개변수를 샘플 수로 바꾼다. `ms * 0.001f * 48000` 꼴은 10 ms 가 479.99 샘플이 되어 정수로 자르면 한 샘플 모자란다. */
        static constexpr float32 kSamplesPerMillisecond = static_cast<float32>( kSampleRate ) / static_cast<float32>( constant::time::kMillisecondsPerSecond );
        /** @brief 믹서가 한 번에 처리하는 프레임 수입니다(5.3 ms). 파라미터와 공간화는 블록마다 갱신합니다. */
        static constexpr uint32 kBlockFrameCount = 256;
        /** @brief 블록 하나의 길이(초)입니다. 이벤트와 음악 페이드가 블록마다 이만큼 진행합니다. */
        static constexpr float32 kBlockSeconds = static_cast<float32>( kBlockFrameCount ) / static_cast<float32>( kSampleRate );

        float32* _pData{ nullptr };  ///< 채널 0 의 첫 샘플입니다. 없으면 빈 블록입니다.
        uint32   _channelCount{ 0 }; ///< 채널 수입니다.
        uint32   _frameCount{ 0 };   ///< 이번 블록의 유효 프레임입니다(`AudioBlockView::kBlockFrameCount` 이하).

        /** @brief 길이 @p duration 의 프레임 수(믹서 샘플레이트, 버림)입니다. 0 이하는 0 이다. 정수로 셈해 10 ms 가 479 프레임이 되는 실수 버림이 없다(약 53 시간까지). */
        static constexpr uint32 secondsToFrames( Duration duration )
        {
            return duration <= Duration::zero() ? 0u : static_cast<uint32>( duration.toNanoseconds() * int64{ kSampleRate } / constant::time::kNanosecondsPerSecond );
        }

        /** @brief 시간 상수 @p milliseconds 의 한 극 평활 계수 e^(-1 / (τ·fs)) 입니다(1 샘플 미만은 1 샘플). 컴프레서 · 리미터의 어택 · 릴리스가 같이 쓴다. */
        static float32 computeTimeCoefficient( float32 milliseconds )
        {
            const float32 samples = MathUtil::max( 1.0f, milliseconds * kSamplesPerMillisecond );
            return MathUtil::pow( MathUtil::kEuler, -1.0f / samples );
        }

        /** @brief 블록이 비어 있는지입니다. */
        bool isEmpty() const { return _pData == nullptr; }
        /** @brief 채널 하나의 샘플(프레임 순서)입니다. */
        float32* getChannel( uint32 channelIndex ) const
        {
            SW_CHECK_INDEX( channelIndex, _channelCount );
            return _pData + static_cast<size_t>( channelIndex ) * AudioBlockView::kBlockFrameCount;
        }
        /** @brief 프레임 @p frameIndex 의 모든 채널 절댓값 최대입니다(채널을 묶은 피크 검출). */
        float32 computeFramePeak( uint32 frameIndex ) const
        {
            float32 peak = 0.0f;
            for ( uint32 channel = 0; channel < _channelCount; ++channel )
            {
                peak = MathUtil::max( peak, MathUtil::abs( getChannel( channel )[frameIndex] ) );
            }
            return peak;
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @class AudioBlockBuffer
     * @brief 평면 블록의 저장소입니다. 레이아웃의 채널 수만큼 한 번에 잡고, 블록마다 다시 잡지 않습니다.
     */
    class AudioBlockBuffer
    {
    public:
        /** @brief 레이아웃의 채널 수만큼 0 으로 채워 잡습니다. 초기화 때만 부릅니다(렌더 중 할당 없음). */
        void allocate( AudioChannelLayout layout )
        {
            _channelCount = AudioChannelLayoutInfo::getChannelCount( layout );
            _listSample.assign( static_cast<size_t>( _channelCount ) * AudioBlockView::kBlockFrameCount, 0.0f );
        }

        /** @brief 앞 @p frameCount 프레임을 모든 채널에서 0 으로 비웁니다. */
        void clear( uint32 frameCount )
        {
            const AudioBlockView view = makeView( frameCount );
            for ( uint32 channelIndex = 0; channelIndex < _channelCount; ++channelIndex )
            {
                Memory::set( view.getChannel( channelIndex ), 0, static_cast<size_t>( frameCount ) * sizeof( float32 ) );
            }
        }

        /** @brief 앞 @p frameCount 프레임을 가리키는 값을 만듭니다. */
        AudioBlockView makeView( uint32 frameCount )
        {
            SW_CHECK_INDEX_OR_END( frameCount, AudioBlockView::kBlockFrameCount ); // 채널 하나의 칸 수를 넘으면 다음 채널을 덮는다
            AudioBlockView view;
            view._pData        = _listSample.data();
            view._channelCount = _channelCount;
            view._frameCount   = frameCount;
            return view;
        }

        /** @brief 채널 수입니다. 잡기 전에는 0 입니다. */
        uint32 getChannelCount() const { return _channelCount; }

    private:
        vector<float32> _listSample{}; /**< 채널 연속 저장입니다. */
        uint32          _channelCount{ 0 };
    };
} // namespace sw
