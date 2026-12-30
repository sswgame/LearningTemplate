/**
 * @file AudioSubsystem.h
 * @brief 오디오 서비스입니다. 엔진(`AudioEngine`: 믹서 그래프, 보이스, 이벤트, 음악)과 출력 장치(`IAudioOutputDevice`, 합성)를 하나씩 가집니다.
 *
 * @note 볼륨과 음소거는 이 서비스가 관리합니다. 값 범위(0~1 클램프)와 "음소거는 master 버스에만 건다"는 규칙은 여기에만 적습니다.
 *       값은 같은 이름의 믹서 버스 사용자 볼륨으로 엔진에 전달됩니다.
 * @note 장치가 없으면(Null 백엔드, 장치를 열지 못한 Windows, 테스트) `update` 가 흐른 시간만큼 엔진을 버퍼에 렌더합니다.
 *       재생 상태(끝남, 음악 박자, 가상 보이스)는 장치가 있을 때와 같이 진행합니다. 렌더한 블록은 리스너 등록(`IAudioRenderListener.h` — 개발 덤프 `Dev/Tools/Client/Audio/AudioDumpSubsystem.cpp` 가 붙는다)에 넘깁니다.
 * @note 출력 형식은 협상합니다. 백엔드가 장치를 열어 채널 수와 마스크를 알려 주면(`openDevice`), 스피커 모드(`audio.speakerMode` → `OutputStream::setSpeakerMode`)로 레이아웃을
 *       정하고(`tryResolveLayout`) 엔진을 그 레이아웃으로 만든 뒤 장치가 엔진을 당기기 시작합니다(`startOutput`). 장치가 그만큼의 채널을 갖지 않는 명시 모드는 오류로 멈춥니다.
 */
#pragma once
#include "Core/Algorithm/ExponentialBackoff.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Subsystem/ToolState.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Audio/AudioChannelLayout.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/IAudioOutputDevice.h"
#include "Engine/Audio/Interface/IEngineAudio.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/EngineFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AudioEngine;
    struct AudioSettings;
    class AudioSubsystem;

    /** @brief 서비스 @p service 를 당길 출력 장치를 만듭니다(`AudioBackendAutoRegister` — 장치는 만들 때 받은 서비스로 엔진을 당기고 유실을 알린다). */
    using AudioOutputDeviceCreateFunction = unique_ptr<IAudioOutputDevice> ( * )( AudioSubsystem& service );

    /**
     * @class AudioSubsystem
     * @brief 오디오 재생과 관리를 위한 서비스입니다. 플랫폼 장치(XAudio2 · ALSA · AAudio · AudioWorklet)는 멤버 `IAudioOutputDevice` 이고, 장치가 없으면(전용 서버 · 테스트) 그 칸이 빈다.
     * @details 오디오 밖(엔진 루프 · 애니메이션 · 시퀀서 · 게임 코드)은 이 클래스를 모르고 창구로 부른다 — 프레임은 `IEngineAudio`, 소리는 `ISoundPlayer`(멤버 `AudioSubsystem::SoundPlayer`),
     *          볼륨 · 음소거 · 스피커 모드는 사용자 설정 핸들러 묶음(`SW_USER_SETTINGS_HANDLER_SET( Audio, … )`). 전용 서버는 오디오 폴더를 짓지 않아 칸이 모두 빈다.
     */
    REFLECT( DevReflect )
    class SW_API AudioSubsystem final : public Subsystem
    {
    public:
        /**
         * @class SoundPlayer
         * @brief 엔진 · 게임 코드의 소리 요청을 오디오 서비스와 엔진에 넘깁니다. 상태는 한 번 쓰는 에미터 번호와 마지막으로 읽은 이벤트 라이브러리입니다.
         * @details 서비스가 서지 않았으면(초기화 전 · 내린 뒤) 내지 않고 0 · false 를 돌려준다. 이벤트 라이브러리를 올리는 일은 할 것이 없으므로 true 다.
         *          `loadEvents` 는 게임 인스턴스가 설 때마다 같은 파일로 불린다. 읽은 파일이 그대로면(`AssetReadDigest::isCurrent`) 다시 읽지 않고 읽어 둔 정의를 엔진에 올린다 —
         *          엔진에 올리고 내리는 길은 그대로라 이벤트의 재생 상태는 새로 읽은 것과 같이 선다(언리얼 사운드 뱅크 에셋이 PIE 를 다시 시작해도 메모리에 남는 자리).
         */
        class SW_API SoundPlayer final : public ISoundPlayer
        {
        public:
            /** @brief `loadEvents` 가 읽어 둔 라이브러리를 다시 썼는지(적중) 새로 읽었는지(실패) 세는 계측 칸의 이름입니다(`CacheStats`). */
            static constexpr const utf8* kEventLibraryCacheName = "AudioEventLibraryFile";

            explicit SoundPlayer( AudioSubsystem& audio );
            ~SoundPlayer() override;

            SoundPlayer( const SoundPlayer& )            = delete;
            SoundPlayer& operator=( const SoundPlayer& ) = delete;

            SoundPlayingID     play( const AssetID& assetID, const hashed_string& bus, const GameObject* pClockSource ) override;
            bool               playMusic( const AssetID& assetID ) override;
            [[nodiscard]] bool playAdaptiveMusic( const AssetID& assetID ) override;
            void               stopMusic() override;
            void               setMusicPaused( bool bPaused ) override;
            optional<float32>  findMusicSeconds() const override;
            [[nodiscard]] bool loadEvents( const AssetID& assetID ) override;
            void               unloadEvents( string_view path ) override;
            SoundPlayingID     postEvent( const PostEventDesc& desc ) override;
            void               setObjectParameter( const GameObject& object, const hashed_string& name, float32 value ) override;
            void               setParameter( const hashed_string& name, float32 value ) override;
            void               setSnapshotIntensity( const hashed_string& name, float32 intensity ) override;
            void               stop( SoundPlayingID playingID, Duration fadeSeconds ) override;
            HeldEmitterID      postEventHeld( const hashed_string& eventName, const float3& position, SoundPlayingID& outPlayingID ) override;
            void               updateHeldEmitter( HeldEmitterID emitterID, const float3& position, const hashed_string& parameter, float32 value ) override;
            void               releaseHeldEmitter( HeldEmitterID emitterID, SoundPlayingID playingID, Duration fadeSeconds ) override;

        private:
            /** @brief 오디오 엔진입니다. 서비스가 서지 않았으면 nullptr 입니다. */
            AudioEngine* findEngine() const;
            /** @brief 한 번 쓰는 에미터를 @p position 에 세웁니다. @p pClockSource 가 있으면 그 배속으로 시작합니다. */
            AudioEmitterID createOneShotEmitter( AudioEngine& engine, const float3& position, const GameObject* pClockSource );
            /** @brief 낸 뒤의 마무리입니다. 따를 시계가 있으면 씬 오디오에 맡기고, 없으면 바로 지웁니다(엔진은 소리가 끝날 때까지 자리를 남긴다). */
            static void finishOneShot( AudioEngine& engine, SoundPlayingID playingID, AudioEmitterID emitterID, const float3& position, const GameObject* pClockSource );

        private:
            /** @brief 한 번 쓰는 에미터 id 의 시작입니다 — 컴포넌트 id(작은 수부터 센다)와 겹치지 않는 높은 자리. */
            static constexpr uint64 kOneShotEmitterBase = uint64{ 1 } << 62;
            /** @brief `loadEvents` 가 읽어 엔진에 올린 라이브러리 한 벌(경로 · 읽으며 기댄 파일 · 정의)입니다. 정의는 .cpp 에 있다(이벤트 라이브러리 헤더가 이 헤더로 새지 않게). */
            struct LoadedEvents;

            AudioSubsystem&                                _audio;             ///< 이 창구를 든 오디오 서비스입니다(수명이 같다).
            IDAllocator<uint64, IDPolicy::AtomicMonotonic> _oneShotEmitterIDs; ///< 한 번 쓰는 에미터 번호 공간입니다(`kOneShotEmitterBase` 에 더한다). 여러 스레드가 소리를 낸다.
            unique_ptr<LoadedEvents>                       _pLoadedEvents;     ///< 마지막으로 성공한 `loadEvents` 의 결과입니다(게임 스레드만 — 올리고 내리는 쪽은 게임 인스턴스다). 내려도(`unloadEvents`) 남는다.
        };

        /**
         * @class OutputStream
         * @brief 출력 장치 하나와 그 스트림의 수명입니다 — 열기 · 스피커 모드 협상 · 닫기 · 유실 뒤 다시 열기, 그리고 장치가 없는 동안의 오프라인 렌더.
         * @details 여는 길(기동 · 스피커 모드 바꾸기 · 다시 열기)은 모두 `open` 과 `start` 를 지나고, 시작하지 못하면 장치를 버려 오프라인으로 선다.
         *          바깥이 부르는 것은 유실 알림 · 앱 멈춤 · 스피커 모드 · 상태 조회이고, 여닫는 순서는 서비스가 정한다. `notifyLost` 말고는 게임 스레드가 부른다.
         */
        class SW_API OutputStream
        {
        public:
            /** @brief 엔진 @p engine 을 당길 장치 @p pDevice 를 듭니다(엔진은 소유하지 않는다). nullptr 이면 장치 없이 오프라인으로만 렌더합니다. */
            OutputStream( AudioEngine& engine, unique_ptr<IAudioOutputDevice> pDevice );

            OutputStream( const OutputStream& )            = delete;
            OutputStream& operator=( const OutputStream& ) = delete;

            /** @brief 장치가 엔진을 당기고 있는지입니다. false 면 `update` 가 렌더합니다. */
            bool isOpen() const { return _bOpen == SW_TRUE; }
            /** @brief 지금 스트림의 언더런 수입니다(`IAudioOutputDevice::getUnderrunCount`). 출력이 닫혀 있으면 0 입니다. */
            uint64 getUnderrunCount() const { return isOpen() ? _pDevice->getUnderrunCount() : 0u; }
            /**
             * @brief (아무 스레드 — 장치 콜백 · 스트림 스레드) 장치 출력이 죽었다고 알립니다. 다음 서비스 갱신이 스트림을 닫고 오프라인 렌더로 넘긴 뒤 백오프 간격으로 다시 엽니다.
             * @details 예전에는 백엔드마다 유실을 따로 다뤘다 — ALSA 는 복원에 지면 쉬지 않고 다시 써 코어 하나를 쓰고 오디오 시계가 실시간보다 빨리 흘렀고, XAudio2 는 유실을 몰라
             *          렌더가 멈춰 재생 끝남을 기다리는 게임 로직이 영영 기다렸다(감사 P0-13). 언리얼 AudioMixer 의 Null 장치 넘김 → 새 기본 장치 스왑과 같은 자리다.
             */
            void notifyLost() { _bLost.store( true, std::memory_order_release ); }
            /**
             * @brief 앱이 멈췄습니다 — 장치 출력을 닫고 멈춘 동안 렌더하지 않습니다(Android onPause · 브라우저 탭 숨김에 소리가 계속 나지 않게, 감사 P-6).
             * @details 언리얼 `FAudioDevice::SuspendContext` · 유니티 `OnApplicationPause` 의 오디오 멈춤 자리다. 재생 상태는 그대로이고 `resume` 뒤 첫 갱신이 장치를 다시 연다.
             */
            void suspend();
            /** @brief 앱이 돌아왔습니다. 다음 갱신이 바로 장치를 다시 엽니다. */
            void resume();
            /** @brief 앱 멈춤으로 출력을 닫아 둔 동안 true 입니다. */
            bool isSuspended() const { return _bSuspended == SW_TRUE; }
            /**
             * @brief 스피커 모드를 정합니다. 서비스 초기화 전이면 값만 두고 `open` 이 씁니다. 그 뒤면 스트림을 멈추고 엔진 레이아웃을 바꾼 뒤 다시 엽니다(재생은 이어집니다).
             * @return 장치가 그 모드만큼의 채널을 갖지 않거나 그래프가 새 레이아웃을 받지 못하면 false 이고 지금 모드와 레이아웃을 그대로 씁니다.
             */
            [[nodiscard]] bool setSpeakerMode( AudioSpeakerMode mode );

            // --- 서비스가 부르는 순서: setReopenDelay → open → (엔진 초기화) → start → 프레임마다 closeIfLost · update → shutdown --------------

            /** @brief 장치를 다시 열어 볼 간격을 정합니다(첫 간격과 상한). 장치 없이 시작하면 첫 갱신이 바로 다시 열어 봅니다. */
            void setReopenDelay( Duration firstDelay, Duration maxDelay );
            /**
             * @brief 장치를 열고 스피커 모드로 레이아웃을 정합니다. 장치가 없거나 열리지 않으면 오프라인으로 낼 레이아웃입니다.
             * @return 장치가 명시 스피커 모드만큼의 채널을 갖지 않으면 장치를 닫고 그 장치의 형식을 오류로 돌려줍니다.
             */
            [[nodiscard]] expected<AudioChannelLayout, AudioOutputDeviceInfo> open();
            /** @brief 연 장치가 엔진의 지금 레이아웃으로 엔진을 당기게 합니다. 시작하지 못하면 장치를 닫고 false 입니다. */
            bool start();
            /** @brief 죽었다는 알림(`notifyLost`)이 있으면 출력을 닫고 오프라인으로 넘깁니다. */
            void closeIfLost();
            /** @brief 장치가 엔진을 당기지 않는 동안 흐른 시간만큼 엔진을 렌더하고, 백오프 간격이 지났으면 장치를 다시 열어 봅니다. 앱이 멈춘 동안은 아무것도 하지 않습니다. */
            void update( float32 deltaSeconds );
            /** @brief 스트림 · 장치를 닫습니다. 돌아온 뒤에는 장치 스레드가 엔진을 당기지 않습니다. */
            void shutdown();

        private:
            /** @brief 스트림만 멈춥니다. 장치는 열어 둔다(스피커 모드 바꾸기 · `close`). */
            void stopStream();
            /** @brief 열린 장치를 닫고 장치 형식을 비웁니다. */
            void discardDevice();
            /** @brief 스트림 · 장치를 닫고 렌더를 게임 스레드로 돌립니다(유실 · 앱 멈춤 · 종료의 공통 몸체). */
            void close();
            /** @brief 장치가 엔진을 당기지 않는 동안 엔진의 레이아웃을 바꿉니다. 그래프가 거절하면 false 이고 지금 레이아웃 그대로다. */
            [[nodiscard]] bool applyChannelLayout( AudioChannelLayout layout );
            /** @brief 흐른 시간만큼 엔진을 버퍼에 렌더해 재생(끝남 · 박자 · 가상 보이스)을 장치가 있을 때와 같이 진행합니다. */
            void renderOffline( float32 deltaSeconds );
            /** @brief 백오프 간격이 지났으면 장치를 다시 열어 출력을 잇습니다. */
            void retryOpen( float32 deltaSeconds );

        private:
            AudioEngine&                   _engine;            ///< 장치가 당기는 엔진입니다(서비스 소유).
            unique_ptr<IAudioOutputDevice> _pDevice;           ///< 출력 장치입니다(없으면 nullptr).
            AudioOutputDeviceInfo          _deviceInfo;        ///< 열린 장치의 형식입니다(장치가 없으면 채널 수 0).
            vector<float32>                _listOfflineBlock;  ///< 장치가 없을 때 렌더하는 버퍼입니다.
            float64                        _offlineFrameDebt;  ///< 장치가 없을 때 아직 렌더하지 않은 프레임(소수)입니다.
            float64                        _reopenSecondsLeft; ///< 장치를 다시 열어 볼 때까지 남은 시간(초)입니다.
            ExponentialBackoff             _reopenBackoff;     ///< 장치 다시 열기의 간격입니다 — 성공하면 처음부터.
            Duration                       _reopenMaxDelay;    ///< 장치 다시 열기 간격의 상한입니다.
            atomic<bool>                   _bLost;             ///< 장치 출력이 죽었다는 알림입니다(아무 스레드).
            AudioSpeakerMode               _speakerMode;       ///< 사용자가 고른 스피커 모드입니다.
            uint8                          _bReady      : 1;   ///< 엔진이 서서 스트림을 여닫을 수 있습니다(첫 `start` 부터 `shutdown` 까지).
            uint8                          _bDeviceOpen : 1;   ///< 장치를 열었습니다.
            uint8                          _bOpen       : 1;   ///< 장치가 엔진을 당기고 있습니다.
            uint8                          _bSuspended  : 1;   ///< 앱 멈춤으로 출력을 닫아 두었습니다.
            [[maybe_unused]] uint8         _reserved    : 4;
        };

        /**
         * @class MusicTrack
         * @brief 지금 배경음악 한 곡(경로 · 재생 번호)입니다. 클립 하나인 곡과 적응형 음악을 같은 자리에 두어 둘 사이에서도 한 곡만 난다.
         * @details 엔진이 선 뒤에만 부른다 — 바깥은 `AudioSubsystem::findMusic` 으로 받는다(초기화 전이면 nullptr).
         */
        class SW_API MusicTrack
        {
        public:
            /** @brief 엔진 @p engine 으로 음악을 냅니다(소유하지 않음). */
            explicit MusicTrack( AudioEngine& engine );

            /** @brief 곡을 바꿀 때의 크로스페이드 길이를 정합니다(`EngineConfig::_audio._musicCrossfade`). */
            void setCrossfade( Duration crossfade ) { _crossfade = crossfade; }
            /** @brief 배경음악(BGM)을 `music` 버스에서 루프로 재생합니다. 같은 곡이 재생 중이면 다시 시작하지 않고, 다른 곡이면 짧게 크로스페이드합니다. */
            bool play( const AssetID& assetID );
            /**
             * @brief 적응형 음악(`*.music.xml`: 구간, 레이어, 전환)을 시작합니다. 구간은 `getEngine().setMusicSegment` 로 바꾸고, 레이어는 게임 파라미터로 조절합니다.
             * @param startOffset 시작 구간 안으로 이만큼 들어간 자리부터 냅니다(`AudioEngine::startMusic`). 같은 음악이 나고 있으면 자리를 옮기지 않으니, 옮기려면 먼저 `stop` 한다.
             * @return 파일을 읽지 못하거나 검사를 통과하지 못하면 false 를 반환합니다.
             */
            bool playAdaptive( const AssetID& assetID, Duration startOffset = Duration::zero() );
            /** @brief 지금 곡을 바로 멈춥니다. */
            void stop();
            /** @brief 지금 곡을 일시정지하거나(@p bPaused) 멈춘 자리에서 재개합니다. 적응형 음악은 구간 시계도 함께 섭니다. */
            void setPaused( bool bPaused );
            /** @brief 걸어 둔 곡이 있는지입니다(끝난 곡도 `stop` 전까지는 있다). */
            bool hasTrack() const { return _path.empty() == false; }
            /** @brief 엔진을 건드리지 않고 곡의 기록만 지웁니다(서비스 종료 — 소리는 엔진이 함께 내린다). */
            void clear();

        private:
            /** @brief @p path 의 곡이 지금 나고 있는지입니다. */
            bool isPlaying( string_view path ) const;
            /**
             * @brief 앞 곡을 크로스페이드 길이로 줄여 멈춥니다. 앞 곡이 없으면 false 입니다.
             * @param bStopAdaptive 적응형 음악 플레이어도 멈춥니다. 적응형 곡을 새로 거는 쪽은 `AudioEngine::startMusic` 이 앞 음악을 스스로 줄이므로 보내지 않습니다.
             */
            bool fadeOutPrevious( bool bStopAdaptive );

        private:
            AudioEngine&   _engine;    ///< 음악을 내는 엔진입니다(서비스 소유).
            string         _path;      ///< 마지막으로 요청된 곡의 경로입니다.
            SoundPlayingID _playingID; ///< 그 곡의 재생 id 입니다.
            Duration       _crossfade; ///< 곡을 바꿀 때의 크로스페이드 길이입니다.
        };

        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 소리

        /** @brief @p pCreateDevice 로 출력 장치를 만들어 듭니다. nullptr 이면 장치 없이 선다(`update` 가 오프라인으로 렌더한다). */
        explicit AudioSubsystem( AudioOutputDeviceCreateFunction pCreateDevice );
        /** @brief 출력 장치를 닫고 엔진을 내립니다(장치는 그 뒤에 사라진다). */
        ~AudioSubsystem() override;

        AudioSubsystem( const AudioSubsystem& )            = delete;
        AudioSubsystem& operator=( const AudioSubsystem& ) = delete;
        AudioSubsystem( AudioSubsystem&& )                 = delete;
        AudioSubsystem& operator=( AudioSubsystem&& )      = delete;

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( IEngineAudio::kOwnerSubsystemName, MemoryTag::Audio );
        /** @brief 기동 순서의 자리 — 장치를 열지 못해도 오프라인으로 선다. 음성 스트리밍이 태스크를 쓴다(전용 서버는 이 폴더를 짓지 않는다). */
        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override { shutdown(); }
        void                    resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8*             findGameInstanceStateName() const override;
        span<const utf8* const> getSubsystemDependencies() const override;
        /** @brief 씬 매니저 · 사용자 설정은 오디오 뒤에 선다 — 오디오를 모르는 쪽이 기능 이름을 적지 않게 기능 쪽이 적는다(서버는 오디오를 짓지 않는다). */
        span<const utf8* const> getSubsystemDependents() const override;
        /** @brief 초기화가 끝났는지 반환합니다. */
        bool isInitialized() const { return _bInitialized; }
        /** @brief 출력 장치와 스트림입니다(유실 알림 · 앱 멈춤 · 스피커 모드 · 언더런). */
        OutputStream&       getOutput() { return _output; }
        const OutputStream& getOutput() const { return _output; }
        /** @brief 배경음악입니다. 초기화 전이거나 내린 뒤면 nullptr 입니다. */
        MusicTrack* findMusic() { return _bInitialized ? &_music : nullptr; }
        /**
         * @brief 클립 하나를 비동기로 재생합니다. 디코드는 워커에서 합니다.
         * @param bus 보낼 버스입니다. 비어 있으면 `sfx` 입니다(`voice`, `ambient`, `ui` 등).
         * @param emitterID 시간 배속을 받을 에미터입니다. 0 이면 배속 없는 2D 입니다.
         * @return 재생 번호입니다. 경로가 비었거나 에셋이 없으면 0 을 반환합니다.
         */
        SoundPlayingID play( const AssetID& assetID, const hashed_string& bus = hashed_string{}, AudioEmitterID emitterID = AudioEmitterID{} );

        /** @brief 마지막으로 읽은 믹서 그래프의 에셋 경로입니다. 코드의 기본 그래프를 쓰면 비어 있습니다. */
        const string& getMixerPath() const { return _mixerPath; }

        /**
         * @brief 그 경로가 지금 쓰는 오디오 데이터(믹서 그래프 · 이벤트 라이브러리 · 읽어 둔 소리 그래프)의 파일인지 반환합니다. 모르는 경로로 이름을 intern 하지 않습니다.
         * @details 핫 리로드가 바뀐 파일마다 묻는 길이다(`AudioReloadAdapter`).
         */
        bool isDataFile( string_view assetPath ) const;
        /**
         * @brief 바뀐 오디오 데이터 파일을 다시 읽어 바꿉니다. 믹서 그래프면 `loadMixer`, 이벤트 라이브러리면 같은 이름으로 `loadEventLibrary`(쿨다운과 순서 커서는 이름으로 이어지고 재생 중인 인스턴스는 끝까지 옛 것을 씁니다).
         *        소리 그래프면 클립 캐시가 다시 굳히고(`AudioClipCache::reloadClip`), 재생 중인 보이스는 옛 그래프로 끝까지 냅니다.
         * @return 읽기나 검사에 실패하면 false 이고 지금 것을 그대로 씁니다. 오디오 데이터 파일이 아니면 false 입니다.
         */
        [[nodiscard]] bool reloadDataFile( const AssetID& assetID );

        /** @brief 엔진을 반환합니다. 이벤트, 파라미터, 스냅샷, 음악, 공간화는 여기서 씁니다. */
        AudioEngine& getEngine() { return *_pEngine; }
        /** @brief 엔진입니다. */
        const AudioEngine& getEngine() const { return *_pEngine; }
        /** @brief 소리 창구입니다(기동 단계가 `ISoundPlayer` 칸으로 건다). */
        SoundPlayer& getSoundPlayer() { return _soundPlayer; }
        /** @brief 엔진 루프의 프레임 창구입니다(기동 단계가 `IEngineAudio` 칸으로 건다 — 서비스가 그 인터페이스를 함께 상속하지 않는다). */
        IEngineAudio& getEngineAudio() { return _engineAudio; }

        /** @brief `auto` · `stereo` · `surround51` · `surround71` · `headphones` 를 읽습니다(사용자 설정 `audio.speakerMode` 의 값). */
        [[nodiscard]] static bool tryParseSpeakerMode( string_view text, AudioSpeakerMode& outMode );

        /**
         * @brief 전체 음소거 여부를 설정합니다.
         * @details 음소거는 master 버스에만 건다. 다른 버스는 자기 볼륨만 가지고 있으므로, 음소거 중에 볼륨을 바꿔도 음소거를 풀면
         *          그 값으로 돌아온다.
         */
        void setMute( bool bMute );

        /** @brief 이름 붙인 버스의 볼륨을 설정합니다. 0~1 밖의 값은 잘립니다. 같은 이름의 믹서 버스에 사용자 볼륨으로 겁니다. */
        void setBusVolume( const hashed_string& bus, float32 volume );

        /**
         * @brief 믹서 창(도구)이 버스 사용자 볼륨 · 음소거 · 솔로를 바꿉니다. 사용자 설정 칸(`setBusVolume` · `setMute`)은 건드리지 않는다.
         * @details 도구 상태라 자동화 단계 사이에 지워지고, 다음 `update` 가 사용자 설정 값으로 믹서를 다시 건다. 설정 칸에 쓰면 `UserSettingsSubsystem::restoreScenarioBaseline` 이
         *          설정 값이 그대로라 다시 걸지 않아 다음 단계로 샜다.
         */
        void setToolBusVolume( const hashed_string& bus, float32 volume );
        void setToolBusMuted( const hashed_string& bus, bool bMuted );
        void setToolBusSolo( const hashed_string& bus, bool bSolo );

    private:
        /**
         * @brief 이름을 붙인 볼륨 버스입니다. 세 버스(`master`, `music`, `sfx`)는 기존 볼륨 필드로 가고, 나머지 이름은 `AudioSubsystem` 의 테이블에 남습니다.
         * @details 어느 이름이든 같은 이름의 믹서 버스 사용자 볼륨에도 반영된다(`AudioEngine::setBusUserVolume`). 그래프에 없는 이름은 값만 남는다.
         */
        struct BusVolume
        {
            hashed_string _bus{};          ///< 버스 이름이다.
            float32       _volume{ 1.0f }; ///< 버스 볼륨이다([0, 1]).
        };

        /** @brief 믹서 창이 버스 상태를 바꿨다고 적고 엔진에 바로 건 판으로 둡니다(`setToolBus*`). */
        void markMixerToolEdited();
        /** @brief 소리 그래프 파일이고 클립 캐시가 이미 읽어 둔 것이면 캐시의 경로를 @p outGraphPath 에 돌려줍니다(핫 리로드 대상). */
        [[nodiscard]] bool tryGetLoadedGraphPath( string_view assetPath, hashed_string& outGraphPath ) const;
        /** @brief 사용자 설정이 정한 볼륨 · 음소거를 엔진 믹서에 겁니다(`initialize`). @p bClearToolState 면 먼저 믹서 창이 건 버스 상태를 지운다(도구 상태를 되돌린 뒤 `update`). */
        void applySettingsMix( bool bClearToolState );
        /** @brief 출력 장치를 닫고 엔진을 내립니다. */
        void shutdown();
        /** @brief 게임이 일시정지했는지 받습니다(바뀐 때만 엔진에 넘긴다 — `AudioEngine::setGamePaused`). */
        void setGamePaused( bool bPaused );
        /** @brief 믹서 그래프를 에셋에서 읽어 교체합니다(게임이 자기 그래프를 쓸 때). 읽기나 검사에 실패하면 false 를 반환하고 현재 그래프를 그대로 씁니다. */
        [[nodiscard]] bool loadMixer( const AssetID& assetID );
        /**
         * @brief 출력 장치를 열고, 스피커 모드로 레이아웃을 정해 엔진을 만들고(기본 믹서 그래프 — `EngineDefaultAssets::_audioMixer`), 장치가 엔진을 당기게 합니다.
         * @details 믹서 그래프를 못 읽거나, 장치가 명시 스피커 모드만큼의 채널을 갖지 않으면 실패입니다. 장치를 열지 못하는 것은 성공이며, 오프라인으로 진행합니다.
         *          @p config 는 장치를 잃었거나 없이 시작했을 때 다시 열어 보는 간격과 클립 캐시 예산이다(`EngineConfig::_audio`).
         *          상한이 첫 간격보다 작거나 캐시 예산이 0 이면 실패입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool initialize( const AudioSettings& config );
        /**
         * @brief 스피커 모드와 장치로 출력 레이아웃을 정합니다.
         * @details `Auto` 는 장치 마스크가 7.1 을 다 가지면 7.1, 5.1(뒤 또는 옆 서라운드)을 가지면 5.1, 아니면 스테레오다(장치 없음도 스테레오).
         *          명시값은 장치가 없으면 그 레이아웃(오프라인 렌더), 장치가 있으면 채널 수가 모자랄 때 false 다(몰래 낮추지 않는다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool tryResolveLayout( AudioSpeakerMode mode, const AudioOutputDeviceInfo& device, AudioChannelLayout& outLayout );
        /** @brief 프레임마다 부릅니다(`IEngineAudio`). 장치가 없으면 흐른 시간만큼 엔진을 렌더해 재생을 진행합니다. */
        FUNCTION( TestCallable )
        void update( float32 deltaSeconds );

    private:
        /** @class EngineAudio @brief `IEngineAudio` 를 서비스의 `update` 로 넘깁니다(수명은 서비스와 같다). */
        class EngineAudio final : public IEngineAudio
        {
        public:
            explicit EngineAudio( AudioSubsystem& owner )
                : _owner{ owner }
            {
            }

            void update( RealSeconds unscaledDeltaTime ) override { _owner.update( unscaledDeltaTime.count() ); }
            void setGamePaused( bool bPaused ) override { _owner.setGamePaused( bPaused ); }

        private:
            AudioSubsystem& _owner;
        };

    private:
        unique_ptr<AudioEngine> _pEngine;              /**< 오디오 엔진입니다. */
        OutputStream            _output;               /**< 출력 장치와 스트림입니다. 엔진 뒤에 선언해 먼저 사라진다 — 장치 스레드가 사라진 엔진을 당기지 않는다. */
        MusicTrack              _music;                /**< 배경음악 한 곡입니다. */
        SoundPlayer             _soundPlayer;          /**< 소리 창구입니다(`ISoundPlayer`). */
        EngineAudio             _engineAudio;          /**< 프레임 창구입니다(`IEngineAudio`). */
        vector<BusVolume>       _listBusVolume;        /**< 사용자 버스 볼륨 [0,1] 입니다. master · music · sfx 는 처음부터 1 로 들어 있어 설정 믹스가 늘 다시 건다. */
        string                  _mixerPath;            /**< 마지막으로 읽은 믹서 그래프 경로입니다. */
        ToolState<bool>         _bMixerToolEdited;     /**< 믹서 창이 버스 상태를 바꿨는지입니다. 되돌려지면 판이 바뀌어 `update` 가 설정 값으로 다시 건다. */
        uint32                  _appliedMixerRevision; /**< 엔진 믹서에 반영한 `_bMixerToolEdited` 의 판입니다. */
        uint8                   _bMuted       : 1;     /**< 음소거 상태입니다. */
        uint8                   _bGamePaused  : 1;     /**< 엔진에 마지막으로 넘긴 게임 일시정지입니다. */
        uint8                   _bInitialized : 1;     /**< initialize 가 끝났는지입니다. */

        SW_SUBSYSTEM_SLOT( AudioSubsystem, Optional, GameVisible );
    };

    /**
     * @struct AudioBackendAutoRegister
     * @brief 플랫폼 장치 백엔드가 스스로 오르는 정적 등록자입니다(`SW_REGISTER_AUDIO_BACKEND` — RHI 백엔드의 `RHIStaticBackendAutoRegister` 와 같은 모양).
     * @details 플랫폼 백엔드 파일(`Audio/Windows/` · `Audio/Linux/` · `Audio/Android/`)이 그 플랫폼 클라이언트 빌드에서만 등록자를 둔다 — 고르는 쪽(`AudioSubsystem::create`)에는 `#if` 가 없다.
     *          정적 초기화 때 머리에 이어 붙는다(배포의 정적 링크는 Engine 을 통째로 넣는다 — `cmake/Modules/Build/ExecutableTargets.cmake`).
     */
    struct SW_API AudioBackendAutoRegister
    {
        const utf8*                     _pName;
        AudioOutputDeviceCreateFunction _pCreate;
        const AudioBackendAutoRegister* _pNext;

        AudioBackendAutoRegister( const utf8* pName, AudioOutputDeviceCreateFunction pCreate );
        /** @brief 장치 @p TBackend 를 만드는 함수입니다(`SW_REGISTER_AUDIO_BACKEND` 가 넘긴다). */
        template <typename TBackend>
        static unique_ptr<IAudioOutputDevice> createBackend( AudioSubsystem& service )
        {
            return make_unique<TBackend>( service );
        }
    };
} // namespace sw

/**
 * @brief 오디오 출력 장치 @p Type(`IAudioOutputDevice` 파생, `AudioSubsystem&` 하나를 받는 생성자)을 등록합니다. 그 백엔드의 `.cpp` 의 `namespace sw` 안, 익명 네임스페이스 밖에서 한 번 씁니다.
 */
#define SW_REGISTER_AUDIO_BACKEND( Type )                                 \
    const ::sw::AudioBackendAutoRegister s_audioBackendAutoRegister##Type \
    {                                                                     \
        #Type, &::sw::AudioBackendAutoRegister::createBackend<Type>       \
    }
