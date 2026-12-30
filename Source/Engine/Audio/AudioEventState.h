/**
 * @file AudioEventState.h
 * @brief 이벤트 재생의 실행 상태(라이브러리 · 이벤트별 기록 · 인스턴스 · 에미터 · 게임 파라미터)를 든 단위를 선언합니다.
 * @details `AudioEngine` 이 하나를 들고 오디오 스레드에서만 만진다. 보이스를 잡고 소리를 내는 일은 엔진이, 어떤 클립을 낼지 · 몇 개까지 낼지는 이 단위가 정한다
 *          (언리얼 `FActiveSound` · `FSoundConcurrencyManager` 가 소스 풀 `FMixerSourceManager` 와 따로 있는 나눔).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Audio/Spatial/AudioSpatializer.h"

namespace sw
{
    struct AudioEventDef;
    struct AudioEventLibrary;
    struct AudioInstanceStatus;
    struct AudioVoiceSlot;
    struct DeterministicRandom64;

    class AudioMixer;
    class AudioVoicePool;
    class Duration;

    /**
     * @class AudioEventState
     * @brief 이벤트 이름 · 재생 id · 에미터 id · 파라미터 이름으로 남는 상태를 들고, 이벤트를 받을지(쿨다운 · 동시 재생 상한)와 낼 클립을 정합니다.
     */
    class SW_API AudioEventState
    {
    public:
        using LibraryMap = unordered_map<hashed_string, shared_ptr<const AudioEventLibrary>>;

        /** @brief 이벤트 하나의 실행 기록입니다. 이름으로 유지되므로 라이브러리를 바꿔도 쿨다운과 순서 커서가 이어집니다. */
        struct EventRecord
        {
            shared_ptr<const AudioEventLibrary> _pLibrary{};
            const AudioEventDef*                _pDesc{ nullptr };
            uint64                              _lastPostFrame{ 0 };
            uint32                              _sequenceCursor{ 0 };
            optional<uint32>                    _lastRandomIndex; ///< 바로 앞에 낸 무작위 클립(아직 없으면 비어 있다)
            bool                                _bPostedOnce{ false };
        };

        /** @brief 받아들인 재생 하나가 낼 것입니다. 볼륨 · 피치는 재생 한 번의 값이라 레이어 보이스가 나눠 씁니다. */
        struct EventPlayback
        {
            uint32  _instanceIndex{ 0 };
            uint32  _firstClip{ 0 };
            uint32  _clipCount{ 1 };
            float32 _volumeDb{ 0.0f };
            float32 _semitones{ 0.0f };
        };

        /** @brief @p voicePool 의 보이스로 소리를 내는 상태 단위를 만듭니다(소유하지 않음 — 엔진이 둘을 함께 든다). */
        explicit AudioEventState( AudioVoicePool& voicePool );

        AudioEventState( const AudioEventState& )            = delete;
        AudioEventState& operator=( const AudioEventState& ) = delete;

        /** @brief 인스턴스 슬롯을 모두 비우고 @p instanceCount 개로 둡니다(엔진 초기화). */
        void reset( uint32 instanceCount );
        /** @brief 라이브러리 · 기록 · 인스턴스 · 에미터 · 파라미터를 모두 지웁니다(엔진 종료). */
        void clear();
        /** @brief 새 그래프로 바뀐 뒤 부릅니다. 인스턴스의 버스 번호를 이름으로 다시 찾고, 슬롯을 그래프의 보이스 상한까지 늘립니다. */
        void applyMixer( const AudioMixer& mixer );
        /** @brief 인스턴스 · 쿨다운 · 순서 커서를 비우고 게임 파라미터를 라이브러리 기본값으로 되돌립니다. 라이브러리와 에미터는 그대로입니다(`AudioEngine::stopAllPlayback`). */
        void resetPlayback();

        // --- 라이브러리 ------------------------------------------------------------------------------------------------

        /**
         * @brief 라이브러리 @p name 을 @p pLibrary 로 바꾸고(nullptr 이면 내린다) 이벤트 표와 파라미터 범위를 맞춥니다.
         * @return 갈아 낸 옛 라이브러리입니다. 마지막 참조일 수 있어 오디오 스레드에서 놓지 않게 부르는 쪽이 게임 스레드로 돌려보냅니다.
         */
        [[nodiscard]] shared_ptr<const AudioEventLibrary> setLibrary( const hashed_string& name, shared_ptr<const AudioEventLibrary> pLibrary );
        const LibraryMap&                                 getLibraries() const { return _mapLibrary; }

        // --- 이벤트 ----------------------------------------------------------------------------------------------------

        /** @brief 로드한 라이브러리가 선언한 이벤트의 기록입니다. 없으면 nullptr 입니다. */
        EventRecord* findEvent( const hashed_string& name );
        /**
         * @brief 이벤트를 받아 인스턴스를 만들고 낼 클립을 고릅니다. 쿨다운 · 동시 재생 상한 · 슬롯 부족이면 버린 수를 올리고 비어 있습니다.
         * @details @p inoutRandom 은 볼륨 → 피치 → 클립 순서로 뽑는다(같은 시드면 같은 소리 — 순서를 바꾸지 않는다).
         */
        [[nodiscard]] optional<EventPlayback> postEvent( EventRecord& inoutRecord, SoundPlayingID playingID, uint32 busIndex, uint64 renderedFrameCount,
                                                         DeterministicRandom64& inoutRandom );
        /** @brief 재생 id 나 에미터의 보이스를 멈춥니다. @p fadeSeconds 가 음수면 이벤트의 값을 씁니다. */
        void stopVoices( SoundPlayingID playingID, AudioEmitterID emitterID, Duration fadeSeconds );
        /** @brief 재생 @p playingID 의 인스턴스 시계를 세우거나 이어 갑니다. */
        void setPaused( SoundPlayingID playingID, bool bPaused );
        /** @brief 보이스 @p slot 을 낸 이벤트의 설명자입니다. 클립 재생 · 음악이면 nullptr 입니다. */
        const AudioEventDef* findVoiceEvent( const AudioVoiceSlot& slot ) const;
        /** @brief 인스턴스의 들림과 거리를 모으고, 보이스가 없는 인스턴스를 비웁니다. */
        void updateInstances();
        /** @brief 멈춰 있지 않은 인스턴스의 경과를 블록 하나만큼 옮깁니다. @p bGamePaused 면 @p mixer 가 세운 버스의 인스턴스도 섭니다. */
        void   advanceInstances( const AudioMixer& mixer, bool bGamePaused );
        uint32 countInstances() const;
        /** @brief 살아 있는 인스턴스의 상태를 슬롯 순서로 @p outListStatus 뒤에 붙입니다(게시용). */
        void collectInstanceStatuses( vector<AudioInstanceStatus>& outListStatus ) const;
        /** @brief 지금까지 낸 이벤트 수입니다. */
        uint64 getPlayedEventCount() const { return _playedEventCount; }
        /** @brief 지금까지 버린 이벤트 수입니다. */
        uint64 getDroppedEventCount() const { return _droppedEventCount; }

        // --- 에미터 ----------------------------------------------------------------------------------------------------

        /** @brief 에미터의 자리 · 속도 · 시간 배율을 정합니다. 처음이면 만들고, 지워 달라고 했던 에미터면 되살립니다. */
        void setEmitter( AudioEmitterID emitterID, const float3& position, const float3& velocity, float32 playbackRate );
        /** @brief 에미터까지 소리가 오는 길을 정합니다. 가림 · 회절은 `updateEmitters` 가 부드럽게 따라가고, 겉보기 위치는 길이 바뀐 블록부터 씁니다. */
        void setEmitterPropagation( AudioEmitterID emitterID, const AudioPropagation& propagation );
        /** @brief 에미터의 이름 붙은 파라미터를 넣거나 고칩니다. */
        void setEmitterParameter( AudioEmitterID emitterID, const hashed_string& name, float32 value );
        /** @brief 에미터를 지워 달라고 적습니다. 바로 지우면 끝나지 않은 원샷이 위치를 잃고 2D 로 돌아가 크게 들리므로 `sweepRemovedEmitters` 가 지웁니다. */
        void removeEmitter( AudioEmitterID emitterID );
        /** @brief 모든 에미터를 @p delta 만큼 옮깁니다. 지운 에미터(한 번짜리 소리)도 씬이 다시 넣어 줄 수 없으므로 함께 옮깁니다. */
        void shiftEmitters( const float3& delta );
        /** @brief 에미터의 가림 값이 이번 블록 동안 @p smoothing 시간 상수로 목표값을 따라가게 합니다. */
        void updateEmitters( Duration smoothing );
        /** @brief 삭제를 요청받은 에미터 중에서 보이스가 남지 않은 것을 지웁니다. */
        void sweepRemovedEmitters();
        /** @brief 에미터의 공간 상태입니다. 없으면 nullptr 입니다. */
        const AudioEmitterState* findEmitter( AudioEmitterID emitterID ) const;

        // --- 게임 파라미터 ---------------------------------------------------------------------------------------------

        /** @brief 파라미터의 목표를 범위로 묶어 정합니다. 따라가는 속도(`_seekSpeed`)가 없으면 값도 바로 바뀝니다. */
        void setParameter( const hashed_string& name, float32 value );
        /** @brief 파라미터를 이 블록만큼 목표로 옮깁니다. */
        void updateParameters();
        bool hasParameter( const hashed_string& name ) const;
        /** @brief 파라미터의 지금 값(따라간 뒤)입니다. 모르는 파라미터면 0 입니다. */
        float32 getParameterValue( const hashed_string& name ) const;
        /** @brief 에미터에서 본 파라미터 값입니다. 에미터 값, 전역 값, 0 순서로 찾습니다. */
        float32 getParameterValue( AudioEmitterID emitterID, const hashed_string& name ) const;

    private:
        /** @brief 에미터 파라미터 값 하나입니다. */
        struct EmitterParameter
        {
            hashed_string _name{};
            float32       _value{ 0.0f };
        };

        /** @brief 에미터 하나입니다. 공간 상태와 에미터 파라미터를 담습니다. */
        struct EmitterRecord
        {
            AudioEmitterState        _state{};
            bool                     _bRemoved{ false }; ///< 지워 달라고 요청했다. 이 에미터의 보이스가 끝나면 지운다.
            vector<EmitterParameter> _listParameter{};
        };

        /** @brief 게임 파라미터 하나의 실행 상태입니다. */
        struct ParameterState
        {
            float32 _value{ 0.0f };
            float32 _target{ 0.0f };
            float32 _minValue{ -1.0e30f };
            float32 _maxValue{ 1.0e30f };
            float32 _seekSpeed{ 0.0f };
        };

        /** @brief 이벤트 인스턴스 하나(재생 id 하나)입니다. */
        struct EventInstance
        {
            shared_ptr<const AudioEventLibrary> _pLibrary{}; ///< 설명자가 있는 라이브러리다. 언로드해도 인스턴스가 참조한다.
            const AudioEventDef*                _pDesc{ nullptr };
            optional<uint32>                    _busIndex{}; ///< `_pDesc->_bus` 의 현재 그래프 버스 번호다(게임 일시정지 판정이 블록마다 이름으로 찾지 않게 한다). 그래프를 바꾸면 `applyMixer` 가 다시 푼다.
            SoundPlayingID                      _playingID{ 0 };
            uint64                              _startFrame{ 0 };
            uint64                              _elapsedFrameCount{ 0 }; ///< 멈춰 있지 않던 블록만 센 렌더 프레임이다(음악 시계와 같은 규칙).
            float32                             _audibility{ 0.0f };     ///< 지난 블록 보이스 목표 게인의 최댓값이다.
            float32                             _distance{ 0.0f };       ///< 지난 블록의 리스너 거리다.
            bool                                _bInUse{ false };
            bool                                _bPaused{ false };   ///< 재생이 멈춰 있다.
            bool                                _bStopping{ false }; ///< 우선순위에서 밀려 페이드아웃 중이다. 동시 재생 상한을 셀 때 뺀다.
        };

        /** @brief 라이브러리 @p library 의 파라미터를 표에 넣습니다(이미 있으면 값은 두고 범위만 다시 정한다). */
        void applyLibraryParameters( const AudioEventLibrary& library );
        /** @brief 이벤트 이름 표를 다시 만듭니다. 이름으로 유지되는 기록은 이어 갑니다. */
        void rebuildEventTable();
        /** @brief 쿨다운과 동시 재생 상한을 봅니다. 상한이면 뺏을 인스턴스를 멈춥니다. 버려야 하면(버린 수를 올리고) false 입니다. */
        [[nodiscard]] bool tryAcceptEvent( const EventRecord& record, uint64 renderedFrameCount );
        /** @brief 이벤트의 살아 있는 인스턴스 수와, 뺏을 인스턴스(정책에 가장 맞는 것)의 번호를 구합니다. 없으면 비어 있습니다. */
        optional<uint32> findStealVictim( const AudioEventDef& event, uint32& outLiveCount ) const;
        /** @brief 컨테이너 종류에 따라 이번에 낼 첫 클립과 개수를 고릅니다(무작위는 앞서 낸 것을 피하고, 순차는 커서를 옮긴다). */
        static void pickClips( EventRecord& inoutRecord, DeterministicRandom64& inoutRandom, EventPlayback& outPlayback );
        /** @brief 빈 인스턴스 슬롯을 잡습니다. 모두 쓰는 중이면 비어 있습니다. */
        optional<uint32> allocateInstance();

    private:
        AudioVoicePool&                              _voicePool;         /**< 이벤트가 소리를 내는 보이스입니다(엔진 소유). */
        LibraryMap                                   _mapLibrary;        /**< 로드한 라이브러리입니다. */
        unordered_map<hashed_string, EventRecord>    _mapEvent;          /**< 이벤트 이름에서 기록으로 가는 맵입니다. */
        vector<EventInstance>                        _listInstance;      /**< 이벤트 인스턴스 슬롯입니다. */
        unordered_map<hashed_string, ParameterState> _mapParameter;      /**< 파라미터 이름에서 상태로 가는 맵입니다. */
        unordered_map<AudioEmitterID, EmitterRecord> _mapEmitter;        /**< 에미터 id 에서 상태로 가는 맵입니다. */
        uint64                                       _playedEventCount;  /**< 재생한 이벤트 수입니다. */
        uint64                                       _droppedEventCount; /**< 버린 이벤트 수입니다. */
    };
} // namespace sw
