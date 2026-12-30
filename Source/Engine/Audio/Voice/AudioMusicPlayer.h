/**
 * @file AudioMusicPlayer.h
 * @brief 적응형 음악(`AudioMusicDef`: 구간 · 레이어 · 전환)을 재생하는 플레이어를 선언합니다.
 * @details 플레이어는 음악 시계 · 재생 위치 · 전환 예약을 들고, 새 구간의 보이스는 시작 요청(`StartRequest`)으로 돌려주어 엔진이 그 자리에서 낸다 — 버스 · 클립 · 일시정지는 엔진이 안다.
 *          `AudioEngine` 이 하나를 들고 오디오 스레드에서만 부른다. Wwise Interactive Music · FMOD 의 전환 타임라인, Godot `AudioStreamInteractive` 처럼
 *          음악의 박 · 마디 맞춤을 일반 이벤트 재생과 따로 두는 나눔이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/EngineConstants.h"

namespace sw
{
    enum class AudioMusicSync : uint8;

    struct AudioMusicDef;
    struct AudioMusicStatus;

    class AudioEventState;
    class AudioVoicePool;

    /**
     * @class AudioMusicPlayer
     * @brief 적응형 음악 하나의 시계 · 재생 위치 · 구간 전환 예약 · 세로 레이어 게인을 맡습니다.
     */
    class SW_API AudioMusicPlayer
    {
    public:
        /** @brief 음악 레이어 · 스팅어 보이스 하나를 시작하는 요청입니다. 클립이 늦게 와도 `_startFrame` 에 맞춰 소리를 낸다. */
        struct VoiceRequest
        {
            hashed_string  _clipPath{};
            hashed_string  _bus{};
            SoundPlayingID _playingID{ 0 };
            uint64         _startFrame{ 0 };                           ///< 소리가 시작할 음악 시계의 프레임이다.
            int32          _segment{ constant::InvalidIndex::kInt32 }; ///< 구간 번호다(스팅어는 `kStingerSegment`).
            int32          _layer{ constant::InvalidIndex::kInt32 };   ///< 레이어 번호다(-1 = 스팅어, 게인을 따라가지 않는다).
            float32        _gain{ 1.0f };                              ///< 시작 레이어 게인(선형)
            LoopMode       _loopMode{ LoopMode::Once };
            Duration       _fadeIn{};
        };

        /**
         * @brief 구간 하나와 그 스팅어를 시작하라는 요청입니다. 레이어 수와 상관없이 크기가 같아 오디오 스레드가 할당하지 않습니다.
         * @details 받은 쪽은 레이어(`makeLayerRequest`)를 번호 순서대로 내다가 처음 실패한 자리에서 멈추고, 스팅어(`makeStingerRequest`)는 그와 상관없이 낸다.
         */
        struct StartRequest
        {
            uint64        _startFrame{ 0 }; ///< 구간이 시작할 음악 시계의 프레임이다.
            int32         _segment{ 0 };
            Duration      _fadeIn{};
            hashed_string _stingerPath{}; ///< 구간과 함께 낼 스팅어 클립이다(없으면 비어 있다).
        };

        /** @brief 음악 시계의 박에 맞춰 @p voicePool 의 보이스를 줄이고, 레이어 게인은 @p eventState 의 게임 파라미터로 정합니다(둘 다 소유하지 않음 — 엔진이 함께 든다). */
        AudioMusicPlayer( AudioVoicePool& voicePool, const AudioEventState& eventState );

        AudioMusicPlayer( const AudioMusicPlayer& )            = delete;
        AudioMusicPlayer& operator=( const AudioMusicPlayer& ) = delete;

        /**
         * @brief 음악을 시작합니다. 재생 중인 음악은 @p fadeSeconds 동안 줄이고, 지금 블록에서 시작 구간을 재생합니다.
         * @param startOffsetFrames 시작 구간 안으로 이만큼 들어간 자리부터 냅니다 — 구간 시계와 레이어 클립이 그 자리에서 시작한다(채보 편집기의 미리 듣기, 언리얼 `UAudioComponent::Play( StartTime )` 자리).
         *                          구간 시작을 음악 시계의 과거에 두므로 시계가 흐른 것보다 멀리는 가지 못하고 흐른 만큼만 건너뛴다(구간 시계가 실제 자리를 그대로 알린다).
         */
        [[nodiscard]] optional<StartRequest> start( shared_ptr<const AudioMusicDef> pMusic, SoundPlayingID playingID, Duration fadeSeconds, uint32 startOffsetFrames );
        /**
         * @brief 구간 전환을 맞춤 지점(박, 마디, 구간 끝)에 예약하고 스팅어를 냅니다. 같은 구간이면 아무것도 하지 않습니다.
         * @param bAtSegmentEnd true 면 전환 규칙과 상관없이 구간 끝에서 전환합니다(루프하지 않는 구간의 다음 구간).
         */
        [[nodiscard]] optional<StartRequest> requestSegment( const hashed_string& segment, bool bAtSegmentEnd );
        /** @brief 음악 보이스를 @p fadeSeconds 로 멈춥니다. */
        void stop( Duration fadeSeconds );
        /** @brief 예약한 전환 시각이 되면 구간을 넘깁니다. 레이어 게인을 파라미터에 맞추고, 루프하지 않는 구간의 끝에는 다음 구간을 연결합니다(그 구간의 시작 요청을 돌려준다). */
        [[nodiscard]] optional<StartRequest> update();
        /** @brief 음악이 멈춰 있지 않으면 음악 시계를 블록 하나만큼 옮깁니다(블록 끝 — 엔진). */
        void advanceClock();
        /**
         * @brief 재생 @p playingID 의 음악을 멈추거나 이어 냅니다. 지금 음악이 아니면 아무것도 하지 않습니다. 보이스는 엔진이 멈춥니다.
         * @details 멈춘 동안 음악 시계(`getClock`)가 서서 구간 위치 · 예약한 전환 · 보이스 시작이 소리와 함께 그 자리에 남는다. 재생 위치가 곧 시계인 유니티 `AudioSource.Pause` · Godot `stream_paused` 의 모양이다
         *          (언리얼은 소리 `UAudioComponent::SetPaused` 와 Quartz 시계 `PauseClock` 을 따로 멈춰야 해 한쪽만 멈출 수 있다).
         */
        void setPaused( SoundPlayingID playingID, bool bPaused );
        /** @brief 음악을 멈춰 두라고 청했는가입니다(`setPaused`). 게임 일시정지는 들지 않는다 — 그것은 블록마다 버스가 정한다. */
        bool isPauseRequested() const { return _bPaused == SW_TRUE; }
        /** @brief 게임 일시정지가 음악 버스를 세웠는지 적습니다(블록마다 — 엔진). */
        void setHeldByGamePause( bool bHeld ) { _bHeldByGamePause = bHeld ? SW_TRUE : SW_FALSE; }
        /** @brief 음악이 내는 버스입니다. 설명자가 비워 두거나 음악이 없으면 `music` 입니다. */
        hashed_string getBus() const;
        /** @brief 음악 시계 — 음악이 멈춰 있지 않던 블록만 센 렌더 프레임입니다. */
        uint64 getClock() const { return _clock; }
        /** @brief 보이스를 건드리지 않고 음악과 시계를 비웁니다(엔진 종료 — 보이스는 엔진이 함께 지운다). */
        void clear();

        /** @brief 음악의 지금 위치입니다(게시용). 음악이 없으면 재생하지 않는 상태입니다. */
        AudioMusicStatus makeStatus() const;
        /** @brief 구간 @p segmentIndex 의 레이어 수입니다. */
        int32 getLayerCount( int32 segmentIndex ) const;
        /** @brief @p request 의 구간에서 레이어 @p layerIndex 를 내는 보이스 요청입니다. */
        VoiceRequest makeLayerRequest( const StartRequest& request, int32 layerIndex ) const;
        /** @brief @p request 의 스팅어를 내는 보이스 요청입니다. */
        VoiceRequest makeStingerRequest( const StartRequest& request ) const;

    private:
        /** @brief 스팅어 보이스의 구간 표시입니다. 레이어가 아니라 구간이 바뀌어도 페이드하지 않습니다. */
        static constexpr int32 kStingerSegment = -2;

        /** @brief 음악이 멈춰 있는지 여부입니다. */
        bool isPaused() const { return _bPaused == SW_TRUE || _bHeldByGamePause == SW_TRUE; }
        /** @brief 재생 위치만 비웁니다. 음악 시계는 이어 갑니다(다음 음악이 같은 시계로 시작한다). */
        void resetPosition();
        /** @brief 현재 구간에서 @p sync 의 다음 맞춤 지점(음악 시계 프레임)을 반환합니다. */
        uint64 computeSyncFrame( AudioMusicSync sync ) const;
        /** @brief 레이어의 목표 게인(선형)을 반환합니다. 볼륨과 파라미터 곡선을 합친 값입니다. */
        float32 computeLayerGain( int32 segmentIndex, int32 layerIndex ) const;
        /** @brief 레이어 보이스의 게인을 파라미터 곡선의 목표로 `_layerFade` 동안 옮깁니다(세로 레이어). */
        void updateLayerGains();

    private:
        AudioVoicePool&                 _voicePool;            /**< 음악이 소리를 내는 보이스입니다(엔진 소유). */
        const AudioEventState&          _eventState;           /**< 레이어 게인 곡선이 읽는 게임 파라미터입니다(엔진 소유). */
        shared_ptr<const AudioMusicDef> _pDesc;                /**< 지금 음악입니다. */
        SoundPlayingID                  _playingID;            /**< 음악의 재생 id 입니다. */
        uint64                          _clock;                /**< 음악 시계입니다(`getClock`). */
        uint64                          _segmentStart;         /**< 현재 구간의 0 박이 있는 음악 시계의 프레임입니다. */
        uint64                          _pendingFrame;         /**< 예약된 전환의 음악 시계 프레임입니다. */
        optional<int32>                 _segment;              /**< 지금 구간입니다(없으면 비어 있다). */
        optional<int32>                 _pendingSegment;       /**< 예약된 다음 구간입니다(없으면 비어 있다). */
        uint8                           _bPaused          : 1; /**< 음악을 멈춰 두었습니다(`setPaused`). */
        uint8                           _bHeldByGamePause : 1; /**< 게임 일시정지가 음악 버스를 세웠습니다. */
        [[maybe_unused]] uint8          _reserved         : 6;
    };
} // namespace sw
