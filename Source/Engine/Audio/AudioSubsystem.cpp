#include "pch.h"

#include "Engine/Audio/AudioSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Audio/Asset/AudioEventLibrary.h"
#include "Engine/Audio/Asset/AudioMusicDef.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Graph/AudioGraphDef.h"
#include "Engine/Audio/IAudioRenderListener.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Gameplay/UserSettings/UserSettingsHandlerRegistry.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSubsystem.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        struct AudioSubsystemInternal
        {
            /** @brief 장치 없이 한 번의 update 가 렌더할 최대 시간(초)입니다. 멈춘 프레임 뒤에 몇 분을 몰아서 렌더하지 않게 합니다. */
            static constexpr float64 kMaxOfflineSecondsPerUpdate = 0.25;
            /** @brief 스피커 모드의 설정 값입니다(이름 → 값 — 열거자 순서와 묶이지 않는다). */
            static constexpr NamedValue<AudioSpeakerMode> kArrSpeakerMode[] = {
                {      "auto",       AudioSpeakerMode::Auto},
                {    "stereo",     AudioSpeakerMode::Stereo},
                {"surround51", AudioSpeakerMode::Surround51},
                {"surround71", AudioSpeakerMode::Surround71},
                {"headphones", AudioSpeakerMode::Headphones},
            };

            /**
             * @brief 클립 에셋이 있는지입니다. 클립 캐시가 이미 받았거나 읽는 중인 경로는 있다고 보고 에셋 조회를 건너뛴다 —
             *        소리를 낼 때마다 디스크 · 팩 조회(경로 문자열 할당 포함)를 되풀이하지 않는다. 처음 요청하는 경로와 실패한 경로만 조회해 없으면 오류로 알린다.
             */
            static bool hasClipAsset( const AudioEngine& engine, const AssetID& assetID )
            {
                const optional<AsyncLoadState> state  = engine.getClipCache().findLoadState( hashed_string( assetID.view() ) );
                const bool                     bKnown = state.has_value() && *state != AsyncLoadState::Failed;
                return bKnown || AssetIO::hasAsset( assetID );
            }

            /** @brief 장치 백엔드 등록자 사슬입니다(상수 초기화 — 정적 초기화 순서와 무관하다). */
            static SW_DEFINE_REGISTRY( getAutoRegisterChain, RegistrationChain<AudioBackendAutoRegister> )

                // 사용자 설정 핸들러(`audio.busVolume` — param 은 버스, `audio.mute`, `audio.speakerMode`). 사용자 설정 폴더는 오디오를 모르고 아래 정적 등록으로 스스로 오른다.
                // 오디오 서비스가 없으면(하네스) 값을 읽기만 하고 넣지 않는다.
                static bool applyBusVolume( const UserSettingApplyParams& context )
            {
                float32 volume{ 0.0f };
                if ( StringUtil::parseFloat( context._value, volume ) == false )
                    return false;
                if ( AudioSubsystem* pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>() )
                    pAudio->setBusVolume( hashed_string( context._param ), volume );
                return true;
            }

            static bool applyMute( const UserSettingApplyParams& context )
            {
                bool bMute{ false };
                if ( StringUtil::tryParseBool( context._value, bMute ) == false )
                    return false;
                if ( AudioSubsystem* pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>() )
                    pAudio->setMute( bMute );
                return true;
            }

            static bool applySpeakerMode( const UserSettingApplyParams& context )
            {
                AudioSpeakerMode mode{ AudioSpeakerMode::Auto };
                if ( AudioSubsystem::tryParseSpeakerMode( context._value, mode ) == false )
                    return false;
                AudioSubsystem* pAudio = engine::EngineScopeUtil::findSubsystem<AudioSubsystem>();
                // 장치가 그만큼의 채널을 갖지 않으면 서비스가 오류를 남기고 거절한다(지금 구성을 그대로 쓴다).
                return pAudio == nullptr || pAudio->getOutput().setSpeakerMode( mode );
            }

            static bool isSpeakerModeName( string_view value )
            {
                AudioSpeakerMode mode{ AudioSpeakerMode::Auto };
                return AudioSubsystem::tryParseSpeakerMode( value, mode );
            }

            static void registerUserSettingsHandlers( UserSettingsHandlerRegistry& registry, vector<Subscription>& outListRegistration )
            {
                outListRegistration.push_back( registry.registerHandler( "audio.busVolume", SW_DELEGATE_FUNCTION( UserSettingHandlerDelegate, &AudioSubsystemInternal::applyBusVolume ) ) );
                outListRegistration.push_back( registry.registerHandler( "audio.mute", SW_DELEGATE_FUNCTION( UserSettingHandlerDelegate, &AudioSubsystemInternal::applyMute ) ) );
                outListRegistration.push_back( registry.registerHandler( "audio.speakerMode", SW_DELEGATE_FUNCTION( UserSettingHandlerDelegate, &AudioSubsystemInternal::applySpeakerMode ),
                                                                         SW_DELEGATE_FUNCTION( UserSettingValueFilterDelegate, &AudioSubsystemInternal::isSpeakerModeName ) ) );
            }

            /**
             * @brief 이 빌드가 담은 플랫폼 장치 백엔드(`AudioBackendAutoRegister` 로 오른 것 — Windows XAudio2 · 리눅스 ALSA · Android AAudio · 웹 AudioWorklet)를 만듭니다.
             * @details 등록된 백엔드가 없거나 둘 이상이면 기동을 멈춘다(장치 없는 오디오로 몰래 바꾸지 않는다). 장치를 열지 않을 쪽(전용 서버 · 테스트)은 `createNull` 을 부른다.
             */
            static unique_ptr<AudioSubsystem> create()
            {
                // 플랫폼 클라이언트 빌드는 백엔드 하나를 담는다 — 구성 단계가 먼저 막는다(Source/Engine/CMakeLists.txt). 여기 닿으면 링크가 등록자를 버린 것이다(장치 없는 오디오로 몰래 바꾸지 않는다).
                const AudioBackendAutoRegister* pAutoRegister = AudioSubsystemInternal::getAutoRegisterChain().findSingle( "audio device backends" );
                if ( pAutoRegister == nullptr )
                    FatalFormat::reportFatalError( "No audio device backend is registered in this build (%#) - a client build links Audio/Windows, Audio/Linux, Audio/Android or Audio/Web", build::kTargetName );
                return make_unique<AudioSubsystem>( pAutoRegister->_pCreate );
            }

            /** @brief 장치를 열지 않는 오디오 시스템입니다(전용 서버, 테스트). 소리 요청은 받아서 버리고, 믹서와 음량 상태는 그대로 유지합니다. */
            static unique_ptr<AudioSubsystem> createNull()
            {
                return make_unique<AudioSubsystem>( nullptr ); // 장치 없음 — 소리 요청은 받아 오프라인으로 렌더한다(5.1 · 7.1 결정적 렌더 · 리스너가 이 길을 쓴다)
            }
        };
    } // namespace

    const UserSettingsHandlerSetAutoRegister s_audioUserSettingsHandlerSetAutoRegister{ "Audio", &AudioSubsystemInternal::registerUserSettingsHandlers };

    AudioBackendAutoRegister::AudioBackendAutoRegister( const utf8* pName, AudioOutputDeviceCreateFunction pCreate )
        : _pName{ pName }
        , _pCreate{ pCreate }
        , _pNext{ AudioSubsystemInternal::getAutoRegisterChain().pushFront( this ) }
    {
    }

    AudioSubsystem::AudioSubsystem( AudioOutputDeviceCreateFunction pCreateDevice )
        : _pEngine{
              make_unique<AudioEngine>()
    }
        , _output{ *_pEngine, pCreateDevice != nullptr ? pCreateDevice( *this ) : nullptr }
        , _music{ *_pEngine }
        , _soundPlayer{ *this }
        , _engineAudio{ *this }
        , _listBusVolume{ BusVolume{ hashed_string( AudioMixerDef::kBusMaster ), 1.0f }, BusVolume{ hashed_string( AudioMixerDef::kBusMusic ), 1.0f }, BusVolume{ hashed_string( AudioMixerDef::kBusSFX ), 1.0f } },
        _mixerPath{},
        _bMixerToolEdited{ *this, false },
        _appliedMixerRevision{ 0 },
        _bMuted{ SW_FALSE },
        _bGamePaused{ SW_FALSE },
        _bInitialized{ SW_FALSE }
    {
    }

    AudioSubsystem::~AudioSubsystem()
    {
        shutdown();
    }

    SubsystemInitResult AudioSubsystem::initializeSubsystem()
    {
        return initialize( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._audio ) ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
    }

    bool AudioSubsystem::initialize( const AudioSettings& config )
    {
        if ( _bInitialized )
            return true;

        // 다시 열기 간격은 설정 파일이 정한다(엔진 설정 바탕 층 — 코드 기본값으로 대신하지 않는다). 판정은 설정 읽기와 같은 `isReopenDelayValid` 다.
        if ( config.isReopenDelayValid() == false )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.InvalidReopenDelay", "EngineConfig _audio: reopen delays must be first > 0 and max >= first (first %# ms, max %# ms)", config._reopenFirstDelay.toMilliseconds(),
                             config._reopenMaxDelay.toMilliseconds() );
            return false;
        }
        // 클립 캐시 예산도 설정 파일이 정한다 — 없으면 캐시가 끝없이 자라므로 기동을 멈춘다.
        if ( config._clipCacheMegabytes == 0 )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.MissingClipCacheBudget", "EngineConfig _audio: _clipCacheMegabytes must be > 0" );
            return false;
        }
        _pEngine->getClipCache().setBudgetBytes( static_cast<uint64>( config._clipCacheMegabytes ) * constant::memory::kBytesPerMegabyte );
        _output.setReopenDelay( config._reopenFirstDelay, config._reopenMaxDelay );
        _music.setCrossfade( config._musicCrossfade );

        // 믹서 그래프는 엔진 데이터가 기준이다. 없거나 틀리면 코드 그래프로 대신하지 않고 기동이 실패한다.
        const string& mixerPath = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._audioMixer.get();
        AudioMixerDef mixerDesc;
        if ( mixerDesc.loadFromAsset( AssetID{ mixerPath } ) == false )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.AudioMixerGraphCould", "Audio mixer graph '%#' could not be loaded", mixerPath );
            return false;
        }
        _mixerPath = mixerPath;

        // 협상: 장치를 열어 형식을 알고, 스피커 모드로 레이아웃을 정한 뒤 엔진을 그 레이아웃으로 만든다. 스트림은 엔진이 선 뒤에 연다.
        const expected<AudioChannelLayout, AudioOutputDeviceInfo> layout = _output.open();
        if ( layout.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.OutputDeviceChannelsMask", "The output device has %# channels (mask 0x%x), fewer than the requested speaker mode needs", layout.error()._channelCount,
                             layout.error()._channelMask );
            return false;
        }
        const uint32 channelCount = AudioChannelLayoutInfo::getChannelCount( *layout );
        if ( _pEngine->initialize( mixerDesc, *layout ) == false )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.AudioEngineRejectedMixer", "Audio engine rejected the mixer graph '%#' for %# output channels", mixerPath, channelCount );
            _output.shutdown();
            return false;
        }

        // 설정 메뉴가 엔진보다 먼저 볼륨을 넣었을 수 있다. 가지고 있던 값을 다시 적용한다.
        applySettingsMix( false );

        const bool bDeviceOutput = _output.start();
        _bInitialized            = SW_TRUE;
        SW_LOG_INFO_ID( "AudioSubsystem.InitializedChannels", "Initialized (%#, %# channels).", bDeviceOutput ? "device output" : "offline - no device", channelCount );
        return true;
    }

    bool AudioSubsystem::tryParseSpeakerMode( string_view text, AudioSpeakerMode& outMode )
    {
        return NamedValue<AudioSpeakerMode>::tryGet( AudioSubsystemInternal::kArrSpeakerMode, text, outMode );
    }

    bool AudioSubsystem::tryResolveLayout( AudioSpeakerMode mode, const AudioOutputDeviceInfo& device, AudioChannelLayout& outLayout )
    {
        const bool         bHasDevice  = device._channelCount > 0;
        constexpr uint32   k71Mask     = AudioChannelLayoutInfo::getChannelMask( AudioChannelLayout::Surround71 );
        constexpr uint32   k51BackMask = AudioChannelLayoutInfo::getChannelMask( AudioChannelLayout::Surround51 );
        constexpr uint32   k51SideMask = AudioChannelLayoutInfo::kSpeakerFrontLeft | AudioChannelLayoutInfo::kSpeakerFrontRight | AudioChannelLayoutInfo::kSpeakerFrontCenter | AudioChannelLayoutInfo::kSpeakerLowFrequency | AudioChannelLayoutInfo::kSpeakerSideLeft |
                                         AudioChannelLayoutInfo::kSpeakerSideRight;
        AudioChannelLayout requested{ AudioChannelLayout::Stereo };
        switch ( mode )
        {
            case AudioSpeakerMode::Auto:
            {
                // 선언된 모드다: 장치 마스크가 다 가진 가장 큰 레이아웃, 아니면 스테레오(그보다 적은 장치는 장치가 아래로 섞는다).
                const uint32 mask = device._channelMask;
                const bool   b71  = bHasDevice && ( mask & k71Mask ) == k71Mask;
                const bool   b51  = bHasDevice && ( ( mask & k51BackMask ) == k51BackMask || ( mask & k51SideMask ) == k51SideMask );
                if ( b71 )
                    outLayout = AudioChannelLayout::Surround71;
                else if ( b51 )
                    outLayout = AudioChannelLayout::Surround51;
                else
                    outLayout = AudioChannelLayout::Stereo;
                return true;
            }
            case AudioSpeakerMode::Stereo:
            {
                requested = AudioChannelLayout::Stereo;
                break;
            }
            case AudioSpeakerMode::Surround51:
            {
                requested = AudioChannelLayout::Surround51;
                break;
            }
            case AudioSpeakerMode::Surround71:
            {
                requested = AudioChannelLayout::Surround71;
                break;
            }
            case AudioSpeakerMode::Headphones:
            {
                requested = AudioChannelLayout::Binaural;
                break;
            }
        }
        // 명시값: 장치가 없으면 그대로(오프라인 렌더), 있으면 채널이 모자랄 때 거절한다. 몰래 낮추지 않는다.
        if ( bHasDevice && device._channelCount < AudioChannelLayoutInfo::getChannelCount( requested ) )
            return false;
        outLayout = requested;
        return true;
    }

    void AudioSubsystem::shutdown()
    {
        if ( _bInitialized == false )
            return;
        // 장치를 먼저 닫는다. 닫힌 뒤에는 장치 스레드가 render 를 호출하지 않으므로 엔진을 해제해도 된다.
        const AudioEngineStats stats = _pEngine->getStats();
        SW_LOG_INFO_ID( "AudioSubsystem.PlayedEventsDroppedCooldown", "Played %# events (%# dropped by cooldown / limits), peak %# mixed voices, %# voices stolen / %# dropped by a full pool, %# s rendered.",
                        stats._playedEventCount, stats._droppedEventCount, stats._peakRealVoiceCount, stats._stolenVoiceCount, stats._droppedVoiceCount,
                        stats._renderedFrameCount / AudioBlockView::kSampleRate );
        _output.shutdown();
        AudioRenderListenerRegistry::notifyStreamEnded( _pEngine->getChannelLayout() );
        _pEngine->shutdown();
        _music.clear();
        _bGamePaused  = SW_FALSE; // 다시 세운 엔진은 멈추지 않은 채 선다 — 다음 프레임이 지금 값을 넘긴다
        _bInitialized = SW_FALSE;
        SW_LOG_INFO_ID( "AudioSubsystem.ShutDown", "Shut down." );
    }

    void AudioSubsystem::setGamePaused( bool bPaused )
    {
        const uint8 value = bPaused ? SW_TRUE : SW_FALSE;
        if ( _bInitialized == false || value == _bGamePaused )
            return;
        _bGamePaused = value;
        _pEngine->setGamePaused( bPaused );
    }

    void AudioSubsystem::update( float32 deltaSeconds )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        if ( _bInitialized == false )
            return;
        _output.closeIfLost();
        if ( _bMixerToolEdited.getRevision() != _appliedMixerRevision )
            applySettingsMix( true ); // 믹서 창의 도구 상태가 되돌려졌다(자동화 단계 사이)
        // 워커(병렬 틱)가 이번 프레임에 낸 요청을 큐에 넣고, 오디오 스레드가 돌려보낸 객체를 게임 스레드에서 놓는다.
        _pEngine->flushCommands();
        _output.update( deltaSeconds );
    }

    SoundPlayingID AudioSubsystem::play( const AssetID& assetID, const hashed_string& bus, AudioEmitterID emitterID )
    {
        const string_view     path = assetID.view();
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        if ( _bInitialized == false || path.empty() )
            return SoundPlayingID{};
        if ( AudioSubsystemInternal::hasClipAsset( *_pEngine, assetID ) == false )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.AudioAssetNotFound", "Audio asset not found: %#", path );
            return SoundPlayingID{};
        }
        AudioEngine::ClipPlayParams params{};
        params._emitterID = emitterID; // 감쇠가 없어 공간화하지 않는다
        return _pEngine->playClip( hashed_string( path ), bus, params );
    }

    void AudioSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary != GameInstanceBoundary::Ended )
            return;
        _music.stop();
        _pEngine->stopAllPlayback();
    }

    void AudioSubsystem::applySettingsMix( bool bClearToolState )
    {
        if ( bClearToolState )
            _pEngine->resetBusUserState();
        _pEngine->setBusMuted( hashed_string( AudioMixerDef::kBusMaster ), _bMuted );
        for ( const BusVolume& busVolume : _listBusVolume )
        {
            _pEngine->setBusUserVolume( busVolume._bus, busVolume._volume );
        }
        _appliedMixerRevision = _bMixerToolEdited.getRevision();
    }

    void AudioSubsystem::markMixerToolEdited()
    {
        _bMixerToolEdited.set( true );
        _appliedMixerRevision = _bMixerToolEdited.getRevision(); // 부르는 쪽이 엔진에 바로 건다
    }

    void AudioSubsystem::setToolBusVolume( const hashed_string& bus, float32 volume )
    {
        markMixerToolEdited();
        _pEngine->setBusUserVolume( bus, MathUtil::clamp( volume, 0.0f, 1.0f ) );
    }

    void AudioSubsystem::setToolBusMuted( const hashed_string& bus, bool bMuted )
    {
        markMixerToolEdited();
        _pEngine->setBusMuted( bus, bMuted );
    }

    void AudioSubsystem::setToolBusSolo( const hashed_string& bus, bool bSolo )
    {
        markMixerToolEdited();
        _pEngine->setBusSolo( bus, bSolo );
    }

    const utf8* AudioSubsystem::findGameInstanceStateName() const
    {
        return _music.hasTrack() ? "music" : nullptr; // 보이스는 오디오 스레드가 멈춘다(`stopAllPlayback`) — 게임 스레드의 게시 값은 블록 하나 늦다
    }

    bool AudioSubsystem::loadMixer( const AssetID& assetID )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag }; // 다시 읽기(개발 도구)가 불러도 그래프 · 보이스 칸은 오디오 줄이다
        const string_view     assetPath = assetID.view();
        AudioMixerDef         mixerDesc;
        if ( mixerDesc.loadFromAsset( assetID ) == false )
            return false;
        if ( _pEngine->loadMixer( mixerDesc ) == false )
            return false;
        _mixerPath = string( assetPath );
        return true;
    }

    void AudioSubsystem::setBusVolume( const hashed_string& bus, float32 volume )
    {
        const float32 clamped = MathUtil::clamp( volume, 0.0f, 1.0f );
        _pEngine->setBusUserVolume( bus, clamped );
        BusVolume* const pBusVolume = VectorUtil::findBy<&BusVolume::_bus>( _listBusVolume, bus );
        if ( pBusVolume != nullptr )
            pBusVolume->_volume = clamped;
        else
            _listBusVolume.push_back( BusVolume{ bus, clamped } );
    }

    void AudioSubsystem::setMute( bool bMute )
    {
        _bMuted = bMute;
        _pEngine->setBusMuted( hashed_string( AudioMixerDef::kBusMaster ), bMute );
    }

    span<const utf8* const> AudioSubsystem::getSubsystemDependencies() const
    {
        // 다시 열기 간격을 엔진 설정에서 읽고, 믹서 그래프를 엔진 기본 에셋 표의 경로로 읽는다(표는 에셋 매니저가 마운트한 뒤에 선다).
        static constexpr const utf8* kArrDependency[] = { TaskSubsystem::kSubsystemName, ConfigSubsystem::kSubsystemName, AssetManager::kSubsystemName, EngineDefaultAssetsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    span<const utf8* const> AudioSubsystem::getSubsystemDependents() const
    {
        static constexpr const utf8* kArrDependent[] = { SceneSubsystem::kSubsystemName, UserSettingsSubsystem::kSubsystemName };
        return kArrDependent;
    }

    bool AudioSubsystem::isDataFile( string_view assetPath ) const
    {
        if ( _bInitialized == false || assetPath.empty() )
            return false;
        const bool    bMixer = _mixerPath.empty() == false && PathUtil::isSameAssetID( _mixerPath, assetPath );
        hashed_string libraryName;
        hashed_string graphPath;
        const bool    bLibrary = _pEngine->tryGetEventLibraryName( assetPath, libraryName );
        const bool    bGraph   = tryGetLoadedGraphPath( assetPath, graphPath );
        return bMixer || bLibrary || bGraph;
    }

    bool AudioSubsystem::tryGetLoadedGraphPath( string_view assetPath, hashed_string& outGraphPath ) const
    {
        // 소리 그래프는 이벤트가 클립처럼 고르므로 클립 캐시가 읽어 둔 것만 다시 읽는다(아직 재생하지 않은 그래프는 처음 재생할 때 새로 읽힌다).
        return StringUtil::endsWith( assetPath, AudioGraphDef::kExtension, TextCase::IgnoreCase ) && _pEngine->getClipCache().tryGetReadyPath( assetPath, outGraphPath );
    }

    bool AudioSubsystem::reloadDataFile( const AssetID& assetID )
    {
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        const string_view     assetPath = assetID.view();
        if ( _bInitialized == false || assetPath.empty() )
            return false;
        const bool    bMixer = _mixerPath.empty() == false && PathUtil::isSameAssetID( _mixerPath, assetPath );
        hashed_string graphPath;
        if ( tryGetLoadedGraphPath( assetPath, graphPath ) )
        {
            const bool bReloaded = _pEngine->getClipCache().reloadClip( graphPath );
            if ( bReloaded )
                SW_LOG_INFO_ID( "AudioSubsystem.AudioGraphReloadedPlaying", "Audio graph reloaded (playing voices finish with the previous graph): %#", assetPath );
            return bReloaded;
        }
        hashed_string libraryName;
        if ( bMixer == false && _pEngine->tryGetEventLibraryName( assetPath, libraryName ) == false )
            return false;
        if ( bMixer )
        {
            const bool bReloaded = loadMixer( AssetID{ _mixerPath } );
            if ( bReloaded )
                SW_LOG_INFO_ID( "AudioSubsystem.MixerGraphReloaded", "Mixer graph reloaded: %#", assetPath );
            return bReloaded;
        }
        AudioEventLibrary library;
        if ( library.loadFromAsset( assetID ) == false )
            return false;
        // 이름은 라이브러리를 처음 올린 이름 그대로여야 같은 라이브러리를 바꾼다.
        if ( _pEngine->loadEventLibrary( libraryName, library ) == false )
            return false;
        SW_LOG_INFO_ID( "AudioSubsystem.EventLibraryReloaded", "Event library reloaded: %#", assetPath );
        return true;
    }

    // 전용 서버 호스트(클라이언트 · 게임 구성의 `-server`, `build._host`)와 헤드리스 작업(단위 테스트 · 쿠킹 · 도구)은 장치를 열지 않는다 — 들을 사람이 없고, 소리 요청은 장치 없이 받는다. 전용 서버 구성은 이 폴더를 짓지 않는다(`SW_EXCLUDED_ENGINE_FOLDERS`).
    // 시나리오 재생도 장치를 열지 않는다. 음악 시계 · 박자가 고정 걸음과 함께 배속으로 흐르게 게임 스레드가 프레임 시간만큼 렌더한다(`engine::EngineSubsystemFactoryContext::StartupContext::_bScenarioPlayback`).
    SW_ENGINE_SUBSYSTEM( AudioSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& build )
    {
        const engine::EngineSubsystemFactoryContext::StartupContext& setup     = *build._pStartupContext;
        const bool                                                   bNoDevice = Subsystem::overlapsHostMask( build._host, EngineSubsystemHost::kServer ) || setup._bHeadlessRequested || setup._bScenarioPlayback;
        AudioSubsystem&                                              audio     = scope.addSubsystem( bNoDevice ? AudioSubsystemInternal::createNull() : AudioSubsystemInternal::create() );
        [[maybe_unused]] const bool                                  bExposed  = scope.exposeMember<IEngineAudio>( audio, audio.getEngineAudio() ) && scope.exposeMember<ISoundPlayer>( audio, audio.getSoundPlayer() );
        SW_ASSERT( bExposed );
    } );

    AudioSubsystem::OutputStream::OutputStream( AudioEngine& engine, unique_ptr<IAudioOutputDevice> pDevice )
        : _engine{ engine }
        , _pDevice{ std::move( pDevice ) }
        , _deviceInfo{}
        , _listOfflineBlock{}
        , _offlineFrameDebt{ 0.0 }
        , _reopenSecondsLeft{ 0.0 }
        , _reopenBackoff{ ExponentialBackoff::createWithRandomSeed( Duration::zero() ) } // `setReopenDelay` 가 설정의 첫 간격으로 바꾼다
        , _reopenMaxDelay{}
        , _bLost{ false }
        , _speakerMode{ AudioSpeakerMode::Auto }
        , _bReady{ SW_FALSE }
        , _bDeviceOpen{ SW_FALSE }
        , _bOpen{ SW_FALSE }
        , _bSuspended{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void AudioSubsystem::OutputStream::setReopenDelay( Duration firstDelay, Duration maxDelay )
    {
        _reopenBackoff     = ExponentialBackoff::createWithRandomSeed( firstDelay );
        _reopenMaxDelay    = maxDelay;
        _reopenSecondsLeft = 0.0;
    }

    expected<AudioChannelLayout, AudioOutputDeviceInfo> AudioSubsystem::OutputStream::open()
    {
        _bDeviceOpen = _pDevice != nullptr && _pDevice->openDevice( _deviceInfo );
        if ( _bDeviceOpen == SW_FALSE )
            _deviceInfo = AudioOutputDeviceInfo{};
        AudioChannelLayout layout{ AudioChannelLayout::Stereo };
        if ( tryResolveLayout( _speakerMode, _deviceInfo, layout ) )
            return layout;
        const AudioOutputDeviceInfo rejected = _deviceInfo;
        discardDevice();
        return unexpected( rejected );
    }

    bool AudioSubsystem::OutputStream::start()
    {
        _bReady = SW_TRUE;
        _bOpen  = _bDeviceOpen == SW_TRUE && _pDevice->startOutput( _engine.getChannelLayout() );
        if ( isOpen() == false )
            discardDevice();
        return isOpen();
    }

    bool AudioSubsystem::OutputStream::setSpeakerMode( AudioSpeakerMode mode )
    {
        if ( _bReady == SW_FALSE )
        {
            _speakerMode = mode;
            return true;
        }
        AudioChannelLayout layout{ AudioChannelLayout::Stereo };
        if ( tryResolveLayout( mode, _deviceInfo, layout ) == false )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.OutputDeviceChannelsFewer", "The output device has %# channels, fewer than the requested speaker mode needs - keeping the current mode", _deviceInfo._channelCount );
            return false;
        }
        if ( layout == _engine.getChannelLayout() )
        {
            _speakerMode = mode;
            return true;
        }
        // 레이아웃은 장치가 엔진을 당기지 않을 때만 바꾼다. 스트림을 닫고, 바꾸고, 엔진의 (새 또는 그대로인) 레이아웃으로 다시 연다.
        stopStream();
        const bool bChanged = applyChannelLayout( layout );
        if ( bChanged )
            _speakerMode = mode;
        if ( _bDeviceOpen == SW_TRUE && start() == false )
            SW_LOG_WARNING_ID( "AudioSubsystem.CouldNotReopenOutput", "Could not reopen the output stream - rendering offline." );
        return bChanged;
    }

    bool AudioSubsystem::OutputStream::applyChannelLayout( AudioChannelLayout layout )
    {
        if ( layout == _engine.getChannelLayout() )
            return true;
        // 리스너(덤프 파일)는 채널 수가 하나다. 옛 레이아웃의 스트림을 먼저 끝낸다.
        AudioRenderListenerRegistry::notifyStreamEnded( _engine.getChannelLayout() );
        return _engine.setChannelLayout( layout );
    }

    void AudioSubsystem::OutputStream::stopStream()
    {
        if ( isOpen() )
            _pDevice->stopOutput();
        _bOpen = SW_FALSE;
    }

    void AudioSubsystem::OutputStream::discardDevice()
    {
        if ( _bDeviceOpen == SW_TRUE )
            _pDevice->closeDevice();
        _bDeviceOpen = SW_FALSE;
        _deviceInfo  = AudioOutputDeviceInfo{};
    }

    void AudioSubsystem::OutputStream::close()
    {
        stopStream();
        discardDevice();
        _offlineFrameDebt = 0.0;
    }

    void AudioSubsystem::OutputStream::shutdown()
    {
        close();
        _bReady = SW_FALSE;
    }

    void AudioSubsystem::OutputStream::closeIfLost()
    {
        if ( _bLost.load( std::memory_order_acquire ) == false )
            return;
        _bLost.store( false, std::memory_order_release );
        close();
        _reopenSecondsLeft = _reopenBackoff.takeDelay( _reopenMaxDelay ).toSeconds();
        SW_LOG_WARNING_ID( "AudioSubsystem.OutputLost", "The audio output device was lost - rendering offline and reopening the default device" );
    }

    void AudioSubsystem::OutputStream::suspend()
    {
        if ( _bReady == SW_FALSE || isSuspended() )
            return;
        _bSuspended = SW_TRUE;
        close();
        SW_LOG_INFO_ID( "AudioSubsystem.OutputSuspended", "Audio output closed while the app is suspended" );
    }

    void AudioSubsystem::OutputStream::resume()
    {
        if ( isSuspended() == false )
            return;
        _bSuspended        = SW_FALSE;
        _reopenSecondsLeft = 0.0; // 다음 갱신이 바로 연다 — 유실이 아니라 멈춤이었으니 백오프를 기다리지 않는다
        _reopenBackoff.reset();
    }

    void AudioSubsystem::OutputStream::update( float32 deltaSeconds )
    {
        if ( isOpen() || isSuspended() )
            return; // 멈춘 동안은 오프라인으로도 렌더하지 않는다 — 게임 시간이 서 있다
        renderOffline( deltaSeconds );
        _engine.flushCommands(); // 방금 이 스레드가 렌더하며 적용한 명령의 반납 객체도 이 프레임에 놓는다
        retryOpen( deltaSeconds );
    }

    void AudioSubsystem::OutputStream::renderOffline( float32 deltaSeconds )
    {
        const float64 seconds = MathUtil::clamp( static_cast<float64>( deltaSeconds ), 0.0, AudioSubsystemInternal::kMaxOfflineSecondsPerUpdate );
        _offlineFrameDebt += seconds * static_cast<float64>( AudioBlockView::kSampleRate );
        const bool               bListened = AudioRenderListenerRegistry::getCount() > 0; // 배포본에는 리스너 등록이 없다
        const AudioChannelLayout layout    = _engine.getChannelLayout();
        _listOfflineBlock.resize( static_cast<size_t>( AudioBlockView::kBlockFrameCount ) * AudioChannelLayoutInfo::getChannelCount( layout ) ); // 레이아웃이 바뀐 뒤 첫 갱신만 크기가 달라진다
        while ( _offlineFrameDebt >= static_cast<float64>( AudioBlockView::kBlockFrameCount ) )
        {
            _engine.render( _listOfflineBlock.data(), AudioBlockView::kBlockFrameCount );
            _offlineFrameDebt -= static_cast<float64>( AudioBlockView::kBlockFrameCount );
            if ( bListened )
                AudioRenderListenerRegistry::notifyRenderedBlock( _listOfflineBlock.data(), AudioBlockView::kBlockFrameCount, layout );
        }
    }

    void AudioSubsystem::OutputStream::retryOpen( float32 deltaSeconds )
    {
        _reopenSecondsLeft -= static_cast<float64>( deltaSeconds );
        if ( _reopenSecondsLeft > 0.0 )
            return;
        _reopenSecondsLeft = _reopenBackoff.takeDelay( _reopenMaxDelay ).toSeconds();
        // 처음 열 때와 같은 규칙(`open`)으로 새 장치에 맞춘다 — 자동이면 5.1 로 돌다 꽂은 스테레오 헤드폰으로 내려가고, 명시한 모드를 못 받는 장치면 열지 않고 다시 시도한다
        // (언리얼 오디오 믹서의 장치 바꾸기도 새 장치의 채널 수로 다시 선다). 예전에는 지금 레이아웃보다 채널이 적은 장치를 끝없이 거절해 소리가 돌아오지 않았다.
        const expected<AudioChannelLayout, AudioOutputDeviceInfo> layout = open();
        if ( layout.has_value() == false || _bDeviceOpen == SW_FALSE )
            return;
        (void)applyChannelLayout( *layout ); // 그래프가 거절하면 지금 레이아웃으로 이어 연다(이유는 엔진이 남긴다)
        if ( start() == false )
            return;
        _reopenBackoff.reset();
        SW_LOG_INFO_ID( "AudioSubsystem.OutputReopened", "Audio output reopened (%# channels)", AudioChannelLayoutInfo::getChannelCount( _engine.getChannelLayout() ) );
    }

    AudioSubsystem::MusicTrack::MusicTrack( AudioEngine& engine )
        : _engine{ engine }
        , _path{}
        , _playingID{ 0 }
        , _crossfade{}
    {
    }

    bool AudioSubsystem::MusicTrack::play( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        if ( path.empty() )
            return false;
        if ( isPlaying( path ) )
            return true;
        // 있는 곡인지 멈추기 전에 확인한다. 없는 곡을 요청했다가 재생 중이던 BGM 만 꺼지면 안 된다.
        if ( AudioSubsystemInternal::hasClipAsset( _engine, assetID ) == false )
        {
            SW_LOG_ERROR_ID( "AudioSubsystem.AudioAssetNotFound", "Audio asset not found: %#", path );
            return false;
        }
        const bool                  bCrossfade = fadeOutPrevious( true );
        AudioEngine::ClipPlayParams params;
        params._loopMode = LoopMode::Loop;
        params._fadeIn   = bCrossfade ? _crossfade : Duration::zero();
        _path            = string( path );
        _playingID       = _engine.playClip( hashed_string( path ), hashed_string( AudioMixerDef::kBusMusic ), params );
        return _playingID.isValid();
    }

    bool AudioSubsystem::MusicTrack::playAdaptive( const AssetID& assetID, Duration startOffset )
    {
        const string_view path = assetID.view();
        if ( path.empty() )
            return false;
        if ( isPlaying( path ) )
            return true;
        shared_ptr<AudioMusicDef> pMusic = make_shared<AudioMusicDef>();
        if ( pMusic->loadFromAsset( assetID ) == false )
            return false;
        (void)fadeOutPrevious( false );
        _path      = string( path );
        _playingID = _engine.startMusic( std::move( pMusic ), _crossfade, startOffset );
        return _playingID.isValid();
    }

    void AudioSubsystem::MusicTrack::stop()
    {
        if ( _playingID.isValid() )
            _engine.stop( _playingID, Duration::zero() );
        _engine.stopMusic( Duration::zero() );
        clear();
    }

    void AudioSubsystem::MusicTrack::setPaused( bool bPaused )
    {
        if ( _playingID.isValid() )
            _engine.setPaused( _playingID, bPaused );
    }

    void AudioSubsystem::MusicTrack::clear()
    {
        _path.clear();
        _playingID = SoundPlayingID{};
    }

    bool AudioSubsystem::MusicTrack::isPlaying( string_view path ) const
    {
        return _path == path && _engine.isPlaying( _playingID );
    }

    bool AudioSubsystem::MusicTrack::fadeOutPrevious( bool bStopAdaptive )
    {
        if ( _playingID.isValid() == false )
            return false;
        _engine.stop( _playingID, _crossfade );
        if ( bStopAdaptive )
            _engine.stopMusic( _crossfade );
        return true;
    }

    struct AudioSubsystem::SoundPlayer::LoadedEvents
    {
        string            _path{};    ///< 읽은 라이브러리의 에셋 id
        AssetReadDigest   _digest{};  ///< 읽으며 기댄 파일(부모 · 프리셋 · 덮어쓰기 층 포함)
        AudioEventLibrary _library{}; ///< 읽어 프리셋까지 편 정의. 엔진은 올릴 때마다 제 사본을 만든다(`AudioEngine::loadEventLibrary`)
    };

    AudioSubsystem::SoundPlayer::SoundPlayer( AudioSubsystem& audio )
        : _audio{ audio }
        , _oneShotEmitterIDs{}
        , _pLoadedEvents{}
    {
    }

    AudioSubsystem::SoundPlayer::~SoundPlayer() = default;

    SoundPlayingID AudioSubsystem::SoundPlayer::play( const AssetID& assetID, const hashed_string& bus, const GameObject* pClockSource )
    {
        AudioEngine* const pEngine = findEngine();
        if ( pEngine == nullptr )
            return SoundPlayingID{};
        if ( pClockSource == nullptr )
            return _audio.play( assetID, bus );
        const AudioEmitterID emitterID = createOneShotEmitter( *pEngine, float3{}, pClockSource );
        const SoundPlayingID playingID = _audio.play( assetID, bus, emitterID );
        finishOneShot( *pEngine, playingID, emitterID, float3{}, pClockSource );
        return playingID;
    }

    AudioEmitterID AudioSubsystem::SoundPlayer::createOneShotEmitter( AudioEngine& engine, const float3& position, const GameObject* pClockSource )
    {
        const AudioEmitterID           emitterID{ kOneShotEmitterBase + _oneShotEmitterIDs.allocate() };
        const GameObjectManager* const pManager = pClockSource != nullptr ? pClockSource->getManager() : nullptr;
        const float32                  rate     = pManager != nullptr ? pManager->getTimeClocks().computeScale( pClockSource->getTimeClock() ) : 1.0f;
        engine.setEmitter( emitterID, position, float3{}, rate );
        return emitterID;
    }

    void AudioSubsystem::SoundPlayer::finishOneShot( AudioEngine& engine, SoundPlayingID playingID, AudioEmitterID emitterID, const float3& position, const GameObject* pClockSource )
    {
        GameObjectManager* const pManager = pClockSource != nullptr ? pClockSource->getMutableManager() : nullptr;
        if ( pManager != nullptr && playingID.isValid() )
            pManager->getSubsystem<SceneAudioSubsystem>().followObjectClock( playingID, emitterID, position, *pClockSource );
        else
            engine.removeEmitter( emitterID );
    }

    bool AudioSubsystem::SoundPlayer::playMusic( const AssetID& assetID )
    {
        MusicTrack* const pMusic = _audio.findMusic();
        return pMusic != nullptr && pMusic->play( assetID );
    }

    bool AudioSubsystem::SoundPlayer::playAdaptiveMusic( const AssetID& assetID )
    {
        MusicTrack* const pMusic = _audio.findMusic();
        return pMusic != nullptr && pMusic->playAdaptive( assetID );
    }

    void AudioSubsystem::SoundPlayer::stopMusic()
    {
        if ( MusicTrack* const pMusic = _audio.findMusic() )
            pMusic->stop();
    }

    void AudioSubsystem::SoundPlayer::setMusicPaused( bool bPaused )
    {
        if ( MusicTrack* const pMusic = _audio.findMusic() )
            pMusic->setPaused( bPaused );
    }

    optional<float32> AudioSubsystem::SoundPlayer::findMusicSeconds() const
    {
        const AudioEngine* const pEngine = findEngine();
        if ( pEngine == nullptr )
            return nullopt;
        const AudioMusicStatus status = pEngine->getMusicStatus();
        if ( status._bPlaying == false || status._tempo <= 0.0f )
            return nullopt;
        return static_cast<float32>( status._beat * static_cast<float64>( constant::time::kSecondsPerMinute ) / static_cast<float64>( status._tempo ) );
    }

    bool AudioSubsystem::SoundPlayer::loadEvents( const AssetID& assetID )
    {
        AudioEngine* pEngine = findEngine();
        if ( pEngine == nullptr )
            return true; // 서지 않은 서비스(헤드리스 하네스)는 낼 소리가 없다
        const hashed_string libraryName = hashed_string( assetID.view() );
        // 같은 파일이고 읽은 것이 그대로면 읽어 둔 정의를 올린다 — 파일 읽기 · 파싱 · 프리셋 펴기를 다시 하지 않는다. 엔진 쪽 검사와 올리기는 새로 읽은 것과 같은 길이다.
        const CacheStatsHandle stats        = CacheStats::getOrCreate( kEventLibraryCacheName );
        const bool             bSameLibrary = _pLoadedEvents != nullptr && PathUtil::isSameAssetID( _pLoadedEvents->_path, assetID.view() );
        if ( bSameLibrary && _pLoadedEvents->_digest.isCurrent() )
        {
            stats.recordHit();
            AssetReadTrace::replay( _pLoadedEvents->_digest ); // 바깥 기록은 이 라이브러리가 기댄 파일을 그대로 안다
            return pEngine->loadEventLibrary( libraryName, _pLoadedEvents->_library );
        }
        stats.recordMiss();
        unique_ptr<LoadedEvents> pLoaded = make_unique<LoadedEvents>();
        {
            // 기록은 정의를 읽는 동안만 연다 — 엔진에 올릴 때 거는 클립 디코드 요청(비동기)은 정의가 기댄 파일이 아니다.
            AssetReadTrace trace;
            if ( pLoaded->_library.loadFromAsset( assetID ) == false )
                return false;
            pLoaded->_digest = trace.makeDigest();
        }
        if ( pEngine->loadEventLibrary( libraryName, pLoaded->_library ) == false )
            return false;
        pLoaded->_path = assetID.str();
        _pLoadedEvents = std::move( pLoaded );
        return true;
    }

    void AudioSubsystem::SoundPlayer::unloadEvents( string_view path )
    {
        AudioEngine* pEngine = findEngine();
        if ( pEngine != nullptr )
            pEngine->unloadEventLibrary( hashed_string( path ) );
    }

    SoundPlayingID AudioSubsystem::SoundPlayer::postEvent( const PostEventDesc& desc )
    {
        SW_ASSERT( desc._pTarget == nullptr || desc._position.has_value() == false ); // 자리는 오브젝트 · 위치 중 하나다
        if ( desc._pTarget != nullptr )
        {
            AudioEmitterComponent* pEmitter = desc._pTarget->getComponent<AudioEmitterComponent>();
            if ( pEmitter == nullptr )
            {
                SW_LOG_ERROR_ID( "AudioSoundPlayer.NoEmitter", "Sound '%#' on '%#' - the object has no AudioEmitterComponent", desc._eventName.c_str(), desc._pTarget->getName().c_str() );
                return SoundPlayingID{};
            }
            return pEmitter->post( desc._eventName );
        }
        AudioEngine* pEngine = findEngine();
        if ( pEngine == nullptr )
            return SoundPlayingID{};
        if ( desc._position.has_value() == false )
            return pEngine->postEvent( desc._eventName );
        // 한 번 쓰는 에미터 — 자리를 두고 내고 바로 지운다. 엔진은 그 자리의 소리가 끝날 때까지 자리를 남긴다.
        const AudioEmitterID emitterID = createOneShotEmitter( *pEngine, *desc._position, desc._pClockSource );
        const SoundPlayingID playingID = pEngine->postEvent( desc._eventName, emitterID );
        finishOneShot( *pEngine, playingID, emitterID, *desc._position, desc._pClockSource );
        return playingID;
    }

    void AudioSubsystem::SoundPlayer::setObjectParameter( const GameObject& object, const hashed_string& name, float32 value )
    {
        object.forEachComponentOfType<AudioEmitterComponent>( [&name, value]( AudioEmitterComponent* pEmitter )
        { pEmitter->setParameter( name, value ); } );
    }

    void AudioSubsystem::SoundPlayer::setParameter( const hashed_string& name, float32 value )
    {
        AudioEngine* pEngine = findEngine();
        if ( pEngine != nullptr )
            pEngine->setParameter( name, value );
    }

    void AudioSubsystem::SoundPlayer::setSnapshotIntensity( const hashed_string& name, float32 intensity )
    {
        AudioEngine* pEngine = findEngine();
        if ( pEngine != nullptr )
            pEngine->setSnapshotIntensity( name, intensity );
    }

    void AudioSubsystem::SoundPlayer::stop( SoundPlayingID playingID, Duration fadeSeconds )
    {
        AudioEngine* pEngine = findEngine();
        if ( pEngine != nullptr && playingID.isValid() )
            pEngine->stop( playingID, fadeSeconds );
    }

    HeldEmitterID AudioSubsystem::SoundPlayer::postEventHeld( const hashed_string& eventName, const float3& position, SoundPlayingID& outPlayingID )
    {
        outPlayingID         = SoundPlayingID{};
        AudioEngine* pEngine = findEngine();
        if ( pEngine == nullptr )
            return HeldEmitterID{};
        // 한 번 쓰는 에미터와 같은 번호 칸이다 — 다른 점은 부른 쪽이 놓을 때까지 지우지 않는 것뿐이다.
        const AudioEmitterID emitterID{ kOneShotEmitterBase + _oneShotEmitterIDs.allocate() };
        pEngine->setEmitter( emitterID, position, float3{} );
        outPlayingID = pEngine->postEvent( eventName, emitterID );
        if ( outPlayingID.isValid() == false )
        {
            pEngine->removeEmitter( emitterID ); // 낼 소리가 없으면 쥘 자리도 없다(호출자가 놓지 않아도 남지 않게)
            return HeldEmitterID{};
        }
        return HeldEmitterID{ emitterID.getValue() };
    }

    void AudioSubsystem::SoundPlayer::updateHeldEmitter( HeldEmitterID emitterID, const float3& position, const hashed_string& parameter, float32 value )
    {
        AudioEngine* pEngine = findEngine();
        if ( pEngine == nullptr || emitterID.isValid() == false )
            return;
        const AudioEmitterID audioEmitterID{ emitterID.getValue() };
        pEngine->setEmitter( audioEmitterID, position, float3{} );
        pEngine->setEmitterParameter( audioEmitterID, parameter, value );
    }

    void AudioSubsystem::SoundPlayer::releaseHeldEmitter( HeldEmitterID emitterID, SoundPlayingID playingID, Duration fadeSeconds )
    {
        AudioEngine* pEngine = findEngine();
        if ( pEngine == nullptr || emitterID.isValid() == false )
            return;
        if ( playingID.isValid() )
            pEngine->stop( playingID, fadeSeconds );
        pEngine->removeEmitter( AudioEmitterID{ emitterID.getValue() } ); // 엔진은 그 자리의 소리가 끝날 때까지 자리를 남긴다(한 번 쓰는 에미터와 같다)
    }

    AudioEngine* AudioSubsystem::SoundPlayer::findEngine() const
    {
        return _audio.isInitialized() ? &_audio.getEngine() : nullptr;
    }
} // namespace sw
