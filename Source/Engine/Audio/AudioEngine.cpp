#include "pch.h"

#include "Engine/Audio/AudioEngine.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioMath.h"
#include "Engine/Audio/Graph/AudioGraph.h"
#include "Engine/Audio/Mix/AudioMixer.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AudioEngineInternal
        {
            /** @brief 버스를 고르지 않은 클립의 버스(sfx)를 채웁니다. 언리얼의 기본 사운드 클래스와 같은 설계 기본값이다. */
            static hashed_string resolveBusName( const hashed_string& bus ) { return bus.empty() ? hashed_string( AudioMixerDef::kBusSFX ) : bus; }

            /** @brief 잠금 안에서 찾은 오류 한 줄을 @p outListError 에 모읍니다 — 로그는 잠금을 놓은 뒤 남긴다(잠금은 잎 잠금, 결정 5-3). */
            template <typename... Args>
            static void appendError( vector<string>& outListError, string_view format, Args&&... args )
            {
                utf8 arrLine[constant::buffer::kMax512]{};
                formatTruncated( arrLine, sizeof( arrLine ), format, std::forward<Args>( args )... );
                outListError.emplace_back( arrLine );
            }

            /** @brief @p eventName 을 선언한 라이브러리 항목(이름 · 라이브러리)입니다. 없으면 nullptr 입니다. 부르는 쪽이 라이브러리 잠금을 쥔다. */
            template <typename TLibraryMap>
            static auto findEventEntry( const TLibraryMap& mapLibrary, const hashed_string& eventName ) -> decltype( &*mapLibrary.begin() )
            {
                for ( const auto& entry : mapLibrary )
                {
                    if ( entry.second->findEvent( eventName ) != nullptr )
                        return &entry;
                }
                return nullptr;
            }
        };
    } // namespace

    AudioEngine::AudioEngine()
        : _clipStore{}
        , _gameThread{}
        , _gameThreadID{}
        , _stagingMutex{}
        , _listStagedCommand{}
        , _listPendingCommand{}
        , _pCommandQueue{ make_unique<ConcurrentQueue<Command, kCommandQueueCapacity, QueueMode::SingleProducerSingleConsumer>>() }
        , _pRetireQueue{ make_unique<ConcurrentQueue<RetiredObjects, kRetireQueueCapacity, QueueMode::SingleProducerSingleConsumer>>() }
        , _applyingCommand{}
        , _retireOverflowCount{}
        , _mapGameLibrary{}
        , _pGameMixerDesc{ nullptr }
        , _libraryMutex{}
        , _libraryGeneration{ 1 }
        , _playingIDs{}
        , _pMixer{ nullptr }
        , _voicePool{}
        , _listInstance{}
        , _blockOutput{}
        , _listAttenuation{}
        , _snapshotMixer{}
        , _musicPlayer{}
        , _mapLibrary{}
        , _mapEventState{}
        , _mapParameter{}
        , _mapEmitter{}
        , _arrListener{}
        , _random{}
        , _renderedFrameCount{ 0 }
        , _musicFrameCount{ 0 }
        , _appliedPlayingID{ 0 }
        , _playedEventCount{ 0 }
        , _droppedEventCount{ 0 }
        , _lastPublishNanoseconds{ 0 }
        , _peakPublishNanoseconds{ 0 }
        , _peakRealVoiceCount{ 0 }
        , _blockCursor{ AudioBlockView::kBlockFrameCount }
        , _layout{ AudioChannelLayout::Stereo }
        , _published{}
        , _bInitialized{ SW_FALSE }
    {
    }

    AudioEngine::~AudioEngine()
    {
        shutdown();
    }

    bool AudioEngine::initialize( const AudioMixerDef& mixerDesc, AudioChannelLayout layout )
    {
        shared_ptr<AudioMixer> pMixer = make_shared<AudioMixer>();
        if ( pMixer->initialize( mixerDesc, layout ) == false )
            return false;
        // 초기화를 부른 스레드가 명령 큐의 생산자다(서비스 · 테스트 모두 게임 스레드에서 세운다).
        _gameThread.attachToCurrentThread();
        _gameThreadID.store( ThreadUtil::getCurrentThreadID(), std::memory_order_release );
        _layout = layout;
        _pMixer = std::move( pMixer );
        _snapshotMixer.resolveSlots( *_pMixer ); // 첫 그래프의 스냅샷 센드 · 이펙트 슬롯(교체는 applyMixer 가 한다)
        shared_ptr<const AudioMixerDef> pGameMixerDesc = make_shared<AudioMixerDef>( mixerDesc );
        {
            ScopedLock<mutex> lock{ _libraryMutex };
            _pGameMixerDesc = std::move( pGameMixerDesc );
        }
        _voicePool.reset( mixerDesc._maxVoiceCount, mixerDesc._maxStealFadeVoiceCount );
        _listInstance.clear();
        _listInstance.resize( mixerDesc._maxVoiceCount );
        _blockOutput.allocate( layout );
        _blockCursor        = AudioBlockView::kBlockFrameCount;
        _renderedFrameCount = 0;
        _musicFrameCount    = 0;
        rebuildAttenuationTable();
        _bInitialized.store( true, std::memory_order_release );
        return true;
    }

    void AudioEngine::shutdown()
    {
        _audioThread.assertHeld(); // 믹스를 도는 오디오 스레드에서, 또는 그 스레드를 멈춘 뒤(종료) 불린다
        if ( _bInitialized.exchange( false, std::memory_order_acq_rel ) == false )
            return;
        // 쌓인 명령과 반납 객체를 버린다 — 오디오 스레드가 멈춘 뒤라(위 역할) 두 큐의 소비자 · 생산자 쪽을 이 스레드가 함께 맡아도 된다.
        {
            ScopedLock<mutex> lock{ _stagingMutex };
            _listStagedCommand.clear();
        }
        _gameThread.assumeHeldByJoinedTask(); // 종료 — 생산자(게임 스레드)가 멈춘 엔진을 내린다
        _listPendingCommand.clear();
        while ( _pCommandQueue->dequeue( _applyingCommand ) )
        {
        }
        _applyingCommand = Command{};
        RetiredObjects retired;
        while ( _pRetireQueue->dequeue( retired ) )
        {
        }
        _voicePool.clear();
        _listInstance.clear();
        _snapshotMixer.clearSnapshots();
        _mapLibrary.clear();
        _mapEventState.clear();
        {
            ScopedLock<mutex> lock{ _libraryMutex };
            _mapGameLibrary.clear();
            _libraryGeneration.fetch_add( 1, std::memory_order_release );
        }
        _mapEmitter.clear();
        _bGamePaused = false;
        _musicPlayer.reset();
        _pMixer.reset();
        _published.clear();
    }

    bool AudioEngine::loadMixer( const AudioMixerDef& mixerDesc )
    {
        shared_ptr<AudioMixer> pMixer = make_shared<AudioMixer>();
        if ( pMixer->initialize( mixerDesc, _layout ) == false )
            return false;
        {
            ScopedLock<mutex> lock{ _libraryMutex };
            _pGameMixerDesc = make_shared<AudioMixerDef>( mixerDesc );
        }
        Command command = Command::make( CommandType::SwapMixer );
        command._pMixer = std::move( pMixer );
        pushCommand( std::move( command ) );
        return true;
    }

    bool AudioEngine::setChannelLayout( AudioChannelLayout layout )
    {
        if ( isInitialized() == false || _pMixer == nullptr )
            return false;
        if ( layout == _layout )
            return true;
        // 밀린 명령(옛 레이아웃으로 만든 그래프 교체 포함)을 먼저 적용한다. 장치가 닫혀 있어 오디오 스레드가 없으므로 여기서 불러도 된다.
        _gameThread.assertHeld();
        submitStagedCommands();
        applyCommands();
        shared_ptr<AudioMixer> pMixer = make_shared<AudioMixer>();
        if ( pMixer->initialize( _pMixer->getDesc(), layout ) == false )
        {
            SW_LOG_ERROR_ID( "AudioEngine.MixerGraphCannotRun", "The mixer graph cannot run with %# output channels - keeping %# channels", AudioChannelLayoutInfo::getChannelCount( layout ),
                             AudioChannelLayoutInfo::getChannelCount( _layout ) );
            return false;
        }
        _layout = layout;
        (void)applyMixer( std::move( pMixer ) ); // 장치가 닫혀 있다 — 게임 스레드가 옛 그래프를 바로 놓는다
        _blockOutput.allocate( layout );
        _blockCursor = AudioBlockView::kBlockFrameCount;
        return true;
    }

    shared_ptr<AudioMixer> AudioEngine::applyMixer( shared_ptr<AudioMixer> pMixer )
    {
        SW_ASSERT( pMixer->getChannelLayout() == _layout );
        shared_ptr<AudioMixer> pPrevious = std::move( _pMixer );
        _pMixer                          = std::move( pMixer );
        _snapshotMixer.applyMixer( *_pMixer ); // 버스 사용자 상태 다시 적용, 스냅샷 설명자 다시 찾기
        // 살아 있는 보이스는 같은 이름의 버스로 옮긴다. 새 그래프에 그 버스가 없으면 보이스를 멈춘다(오류는 resolveBusIndex 가 남긴다).
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( slot._bInUse == false )
                continue;
            const optional<uint32> busIndex = resolveBusIndex( slot._busName );
            if ( busIndex.has_value() )
                slot._busIndex = *busIndex;
            else
                AudioVoicePool::free( slot );
        }
        for ( EventInstance& instance : _listInstance )
        {
            if ( instance._bInUse && instance._pDesc != nullptr )
                instance._busIndex = _pMixer->findBusIndex( AudioEngineInternal::resolveBusName( instance._pDesc->_bus ) ); // 새 그래프에 없으면 비어 일시정지에 묶이지 않는다(옛 판정과 같다)
        }
        // 슬롯 수(여분 포함)와 상한을 견주지 않는다 — 여분만큼의 증가가 빠졌다. `growTo` 는 늘 것이 없으면 아무것도 하지 않는다.
        _voicePool.growTo( _pMixer->getDesc()._maxVoiceCount, _pMixer->getDesc()._maxStealFadeVoiceCount );
        if ( _listInstance.size() < _pMixer->getDesc()._maxVoiceCount )
            _listInstance.resize( _pMixer->getDesc()._maxVoiceCount );
        rebuildAttenuationTable();
        return pPrevious;
    }

    bool AudioEngine::loadEventLibrary( const hashed_string& libraryName, const AudioEventLibrary& library )
    {
        const string_view sourceName = libraryName.view();
        if ( ValidationContext::validateAndReport( library, sourceName ) == false )
            return false;

        // 잠금 안에서는 검사와 표 갱신만 하고, 오류 로그 · 클립 요청 · 명령은 잠금을 놓은 뒤에 한다.
        vector<string>                      listError;
        shared_ptr<const AudioEventLibrary> pLibrary;
        {
            ScopedLock<mutex> lock{ _libraryMutex };
            loadEventLibraryLocked( libraryName, library, listError, pLibrary );
        }
        for ( const string& error : listError )
        {
            SW_LOG_ERROR_ID( "AudioEngine.EventLibraryError", "%#", error.c_str() );
        }
        if ( pLibrary == nullptr )
            return false;

        // 뱅크를 로드하듯 클립 디코드를 미리 요청해 둔다. 첫 재생이 디코드를 기다리지 않게 하려는 것이다.
        for ( const AudioEventDef& event : pLibrary->_listEvent )
        {
            for ( const AudioClipEntry& clip : event._listClip )
            {
                _clipStore.requestClip( clip._path.getKey() );
            }
        }
        Command command   = Command::make( CommandType::SetLibrary );
        command._name     = libraryName;
        command._pLibrary = std::move( pLibrary );
        pushCommand( std::move( command ) );
        return true;
    }

    void AudioEngine::loadEventLibraryLocked( const hashed_string& libraryName, const AudioEventLibrary& library, vector<string>& outListError,
                                              shared_ptr<const AudioEventLibrary>& outLibrary )
    {
        using Internal               = AudioEngineInternal;
        const string_view sourceName = libraryName.view();
        bool              bValid     = true;
        for ( const AudioEventDef& event : library._listEvent )
        {
            if ( _pGameMixerDesc == nullptr || _pGameMixerDesc->findBusIndex( event._bus ).has_value() == false )
            {
                Internal::appendError( outListError, "%#: event '%#' sends to unknown bus '%#'", sourceName, event._name.c_str(), event._bus.c_str() );
                bValid = false;
            }
            if ( event._attenuation.empty() == false )
            {
                const bool bInMixer = _pGameMixerDesc != nullptr && _pGameMixerDesc->findAttenuation( event._attenuation ) != nullptr;
                bool       bFound   = bInMixer || library.findAttenuation( event._attenuation ) != nullptr;
                for ( const auto& entry : _mapGameLibrary )
                {
                    bFound = bFound || entry.second->findAttenuation( event._attenuation ) != nullptr;
                }
                if ( bFound == false )
                {
                    Internal::appendError( outListError, "%#: event '%#' uses unknown attenuation '%#'", sourceName, event._name.c_str(), event._attenuation.c_str() );
                    bValid = false;
                }
            }
        }
        for ( const auto& entry : _mapGameLibrary )
        {
            if ( entry.first == libraryName )
                continue;
            for ( const AudioEventDef& event : library._listEvent )
            {
                if ( entry.second->findEvent( event._name ) != nullptr )
                {
                    Internal::appendError( outListError, "%#: event '%#' is already declared by '%#'", sourceName, event._name.c_str(), entry.first.c_str() );
                    bValid = false;
                }
            }
            for ( const AudioParameterDef& parameter : library._listParameter )
            {
                if ( entry.second->findParameter( parameter._name ) != nullptr )
                {
                    Internal::appendError( outListError, "%#: parameter '%#' is already declared by '%#'", sourceName, parameter._name.c_str(), entry.first.c_str() );
                    bValid = false;
                }
            }
        }
        if ( bValid == false )
            return;

        outLibrary                   = make_shared<AudioEventLibrary>( library );
        _mapGameLibrary[libraryName] = outLibrary;
        _libraryGeneration.fetch_add( 1, std::memory_order_release );
    }

    void AudioEngine::unloadEventLibrary( const hashed_string& libraryName )
    {
        {
            ScopedLock<mutex> lock{ _libraryMutex };
            if ( _mapGameLibrary.erase( libraryName ) == 0 )
                return;
            _libraryGeneration.fetch_add( 1, std::memory_order_release );
        }
        Command command = Command::make( CommandType::SetLibrary );
        command._name   = libraryName;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::getBusStatuses( vector<AudioBusStatus>& outListStatus ) const
    {
        _published.getBusStatuses( outListStatus );
    }

    void AudioEngine::collectEventNames( vector<hashed_string>& outListName ) const
    {
        outListName.clear();
        ScopedLock<mutex> lock{ _libraryMutex };
        for ( const auto& entry : _mapGameLibrary )
        {
            for ( const AudioEventDef& eventDesc : entry.second->_listEvent )
            {
                outListName.push_back( eventDesc._name );
            }
        }
    }

    bool AudioEngine::tryGetEventDesc( const hashed_string& eventName, AudioEventDef& outDesc, hashed_string& outLibraryName,
                                       AudioAttenuationDef* pOutAttenuation ) const
    {
        ScopedLock<mutex> lock{ _libraryMutex };
        const auto* const pEntry = AudioEngineInternal::findEventEntry( _mapGameLibrary, eventName );
        if ( pEntry == nullptr )
            return false;
        const AudioEventDef& event = *pEntry->second->findEvent( eventName );
        outDesc                    = event;
        outLibraryName             = pEntry->first;
        if ( pOutAttenuation == nullptr )
            return true;
        *pOutAttenuation = AudioAttenuationDef{};
        if ( event._attenuation.empty() )
            return true;
        const AudioAttenuationDef* pAttenuation = pEntry->second->findAttenuation( event._attenuation );
        if ( pAttenuation == nullptr && _pGameMixerDesc != nullptr )
            pAttenuation = _pGameMixerDesc->findAttenuation( event._attenuation );
        if ( pAttenuation != nullptr )
            *pOutAttenuation = *pAttenuation;
        return true;
    }

    void AudioEngine::getInstanceStatuses( vector<AudioInstanceStatus>& outListStatus ) const
    {
        _published.getInstanceStatuses( outListStatus );
    }

    void AudioEngine::takeSubtitleCues( vector<AudioSubtitleCue>& outListCue )
    {
        _published.takeSubtitleCues( outListCue );
    }

    bool AudioEngine::hasEvent( const hashed_string& eventName ) const
    {
        ScopedLock<mutex> lock{ _libraryMutex };
        return AudioEngineInternal::findEventEntry( _mapGameLibrary, eventName ) != nullptr;
    }

    bool AudioEngine::tryGetEventLibraryName( string_view libraryName, hashed_string& outLibraryName ) const
    {
        ScopedLock<mutex> lock{ _libraryMutex };
        for ( const auto& entry : _mapGameLibrary )
        {
            if ( PathUtil::isSameAssetID( entry.first.view(), libraryName ) )
            {
                outLibraryName = entry.first;
                return true;
            }
        }
        return false;
    }

    void AudioEngine::setRandomSeed( uint64 seed )
    {
        Command command = Command::make( CommandType::SetRandomSeed );
        command._seed   = seed;
        pushCommand( std::move( command ) );
    }

    SoundPlayingID AudioEngine::postEvent( const hashed_string& eventName, AudioEmitterID emitterID )
    {
        // 라이브러리를 참조한 채 잠금을 푼다. 다른 스레드가 그 사이에 언로드해도 설명자는 살아 있다.
        const AudioEventDef*                pEvent = nullptr;
        shared_ptr<const AudioEventLibrary> pLibrary;
        {
            ScopedLock<mutex> lock{ _libraryMutex };
            const auto* const pEntry = AudioEngineInternal::findEventEntry( _mapGameLibrary, eventName );
            if ( pEntry != nullptr )
            {
                pLibrary = pEntry->second;
                pEvent   = pLibrary->findEvent( eventName );
            }
        }
        if ( pEvent == nullptr )
        {
            SW_LOG_ERROR_ID( "AudioEngine.UnknownAudioEvent", "Unknown audio event '%#'", eventName.c_str() );
            return SoundPlayingID{};
        }
        for ( const AudioClipEntry& clip : pEvent->_listClip )
        {
            _clipStore.requestClip( clip._path.getKey() );
        }

        Command command    = Command::make( CommandType::PostEvent );
        command._name      = eventName;
        command._emitterID = emitterID;
        return pushCommand( std::move( command ) );
    }

    SoundPlayingID AudioEngine::playClip( const hashed_string& path, const hashed_string& bus, const AudioClipPlayParams& params )
    {
        if ( path.empty() )
            return SoundPlayingID{};
        _clipStore.requestClip( path );
        Command command     = Command::make( CommandType::PlayClip );
        command._path       = path;
        command._name       = bus;
        command._clipParams = params;
        return pushCommand( std::move( command ) );
    }

    void AudioEngine::stop( SoundPlayingID playingID, Duration fadeSeconds )
    {
        Command command    = Command::make( CommandType::Stop );
        command._playingID = playingID;
        command._fade      = fadeSeconds;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::stopEmitter( AudioEmitterID emitterID, Duration fadeSeconds )
    {
        Command command    = Command::make( CommandType::StopEmitter );
        command._emitterID = emitterID;
        command._fade      = fadeSeconds;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::stopAllPlayback()
    {
        pushCommand( Command::make( CommandType::StopAll ) );
    }

    void AudioEngine::setPaused( SoundPlayingID playingID, bool bPaused )
    {
        Command command    = Command::make( CommandType::SetPaused );
        command._playingID = playingID;
        command._bFlag     = bPaused;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setGamePaused( bool bPaused )
    {
        Command command = Command::make( CommandType::SetGamePaused );
        command._bFlag  = bPaused;
        pushCommand( std::move( command ) );
    }

    bool AudioEngine::isBusHeldByGamePause( uint32 busIndex ) const
    {
        return _bGamePaused && _pMixer->shouldPlayInGamePause( busIndex ) == false;
    }

    bool AudioEngine::isInstanceHeld( const EventInstance& instance ) const
    {
        if ( instance._bPaused )
            return true;
        if ( _bGamePaused == false || instance._pDesc == nullptr )
            return false;
        return instance._busIndex.has_value() && isBusHeldByGamePause( *instance._busIndex );
    }

    SoundPlayingID AudioEngine::startMusic( shared_ptr<const AudioMusicDef> pMusic, Duration fadeSeconds, Duration startOffset )
    {
        // 코드로 만든 설명자도 파일과 같은 검사를 거친다 — 믹서 · 이벤트 라이브러리 입구와 같고, 오디오 스레드는 곡선에 키가 있다고 믿고 읽는다.
        if ( pMusic == nullptr || ValidationContext::validateAndReport( *pMusic, "music" ) == false )
            return SoundPlayingID{};
        for ( const AudioMusicSegmentDef& segment : pMusic->_listSegment )
        {
            for ( const AudioMusicLayerDef& layer : segment._listLayer )
            {
                _clipStore.requestClip( layer._path.getKey() );
            }
        }
        for ( const AudioMusicTransitionDef& transition : pMusic->_listTransition )
        {
            _clipStore.requestClip( transition._stinger.getKey() );
        }
        Command command      = Command::make( CommandType::StartMusic );
        command._pMusic      = std::move( pMusic );
        command._fade        = fadeSeconds;
        command._startOffset = startOffset;
        return pushCommand( std::move( command ) );
    }

    void AudioEngine::setMusicSegment( const hashed_string& segment )
    {
        Command command = Command::make( CommandType::SetMusicSegment );
        command._name   = segment;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::stopMusic( Duration fadeSeconds )
    {
        Command command = Command::make( CommandType::StopMusic );
        command._fade   = fadeSeconds;
        pushCommand( std::move( command ) );
    }

    AudioMusicStatus AudioEngine::getMusicStatus() const
    {
        return _published.getMusicStatus();
    }

    void AudioEngine::setBusUserVolume( const hashed_string& bus, float32 volume )
    {
        Command command = Command::make( CommandType::SetBusUserVolume );
        command._name   = bus;
        command._value  = volume;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setBusMuted( const hashed_string& bus, bool bMuted )
    {
        Command command = Command::make( CommandType::SetBusMuted );
        command._name   = bus;
        command._bFlag  = bMuted;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setBusSolo( const hashed_string& bus, bool bSolo )
    {
        Command command = Command::make( CommandType::SetBusSolo );
        command._name   = bus;
        command._bFlag  = bSolo;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::resetBusUserState()
    {
        pushCommand( Command::make( CommandType::ResetBusUserState ) );
    }

    void AudioEngine::setParameter( const hashed_string& name, float32 value )
    {
        Command command = Command::make( CommandType::SetParameter );
        command._name   = name;
        command._value  = value;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setEmitterParameter( AudioEmitterID emitterID, const hashed_string& name, float32 value )
    {
        if ( emitterID.isValid() == false )
            return;
        Command command    = Command::make( CommandType::SetEmitterParameter );
        command._emitterID = emitterID;
        command._name      = name;
        command._value     = value;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::startSnapshot( const hashed_string& name )
    {
        Command command = Command::make( CommandType::StartSnapshot );
        command._name   = name;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::stopSnapshot( const hashed_string& name )
    {
        Command command = Command::make( CommandType::StopSnapshot );
        command._name   = name;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setSnapshotIntensity( const hashed_string& name, float32 intensity )
    {
        Command command = Command::make( CommandType::SetSnapshotIntensity );
        command._name   = name;
        command._value  = MathUtil::saturate( intensity );
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setListener( uint32 listenerIndex, const AudioListenerState& state )
    {
        if ( listenerIndex >= kMaxListenerCount )
            return;
        Command command   = Command::make( CommandType::SetListener );
        command._index    = listenerIndex;
        command._listener = state;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setEmitter( AudioEmitterID emitterID, const float3& position, const float3& velocity, float32 playbackRate )
    {
        if ( emitterID.isValid() == false )
            return;
        Command command    = Command::make( CommandType::SetEmitter );
        command._emitterID = emitterID;
        command._position  = position;
        command._velocity  = velocity;
        command._value     = MathUtil::isFinite( playbackRate ) ? playbackRate : 0.0f; // NaN 은 보이스의 재생 위치를 깨뜨린다
        pushCommand( std::move( command ) );
    }

    void AudioEngine::setEmitterPropagation( AudioEmitterID emitterID, const AudioPropagation& propagation )
    {
        if ( emitterID.isValid() == false )
            return;
        Command command                   = Command::make( CommandType::SetEmitterPropagation );
        command._emitterID                = emitterID;
        command._propagation              = propagation;
        command._propagation._occlusion   = MathUtil::saturate( propagation._occlusion );
        command._propagation._diffraction = MathUtil::saturate( propagation._diffraction );
        pushCommand( std::move( command ) );
    }

    void AudioEngine::removeEmitter( AudioEmitterID emitterID )
    {
        Command command    = Command::make( CommandType::RemoveEmitter );
        command._emitterID = emitterID;
        pushCommand( std::move( command ) );
    }

    void AudioEngine::shiftWorldOrigin( const float3& delta )
    {
        Command command   = Command::make( CommandType::ShiftWorldOrigin );
        command._position = delta;
        pushCommand( std::move( command ) );
    }

    bool AudioEngine::isPlaying( SoundPlayingID playingID ) const
    {
        if ( playingID.isValid() == false )
            return false;
        return _published.isPlaying( playingID, _playingIDs.getNextValue() );
    }

    AudioEngineStats AudioEngine::getStats() const
    {
        return _published.getStats();
    }

    bool AudioEngine::isOnGameThread() const
    {
        const thread::id owner = _gameThreadID.load( std::memory_order_acquire );
        return owner == thread::id{} || owner == ThreadUtil::getCurrentThreadID();
    }

    bool AudioEngine::Command::startsPlayback() const
    {
        const bool bClipOrEvent = _type == CommandType::PlayClip || _type == CommandType::PostEvent;
        return bClipOrEvent || _type == CommandType::StartMusic;
    }

    SoundPlayingID AudioEngine::pushCommand( Command&& command )
    {
        // id 는 대기 목록에 넣는 잠금 안에서 매긴다. 대기 목록은 순서 그대로 큐에 들어가므로 큐 순서와 id 순서가 같다 — "아직 처리되지 않은 id" 판정(`isPlaying`)이 맞다.
        SoundPlayingID playingID;
        {
            ScopedLock<mutex> lock{ _stagingMutex };
            if ( command.startsPlayback() )
            {
                playingID          = SoundPlayingID{ _playingIDs.allocate() };
                command._playingID = playingID;
            }
            _listStagedCommand.push_back( std::move( command ) );
        }
        // 게임 스레드는 바로 큐에 넣는다(지연 없음). 워커(병렬 틱)의 요청은 게임 스레드의 다음 요청이나 프레임(`flushCommands`)에 들어간다. 생산자는 늘 하나다.
        if ( isOnGameThread() )
        {
            _gameThread.assertHeld();
            submitStagedCommands();
        }
        return playingID;
    }

    void AudioEngine::submitStagedCommands()
    {
        {
            ScopedLock<mutex> lock{ _stagingMutex };
            if ( _listPendingCommand.empty() )
            {
                _listPendingCommand.swap( _listStagedCommand );
            }
            else
            {
                for ( Command& staged : _listStagedCommand )
                {
                    _listPendingCommand.push_back( std::move( staged ) );
                }
                _listStagedCommand.clear();
            }
        }
        size_t pushedCount = 0;
        while ( pushedCount < _listPendingCommand.size() && _pCommandQueue->tryEnqueue( _listPendingCommand[pushedCount] ) )
        {
            ++pushedCount;
        }
        _listPendingCommand.erase( _listPendingCommand.begin(), _listPendingCommand.begin() + static_cast<ptrdiff_t>( pushedCount ) );
    }

    void AudioEngine::flushCommands()
    {
        _gameThread.assertHeld();
        submitStagedCommands();
        // 오디오 스레드가 돌려보낸 객체를 여기서 놓는다 — 마지막 참조면 소멸자 · 해제가 게임 스레드에서 돈다.
        RetiredObjects retired;
        while ( _pRetireQueue->dequeue( retired ) )
        {
            retired = RetiredObjects{};
        }
    }

    void AudioEngine::retireCommandObjects( Command& command )
    {
        const bool bNothingHeld = command._pMixer == nullptr && command._pLibrary == nullptr && command._pMusic == nullptr;
        if ( bNothingHeld )
            return;
        RetiredObjects retired{ std::move( command._pMixer ), std::move( command._pLibrary ), std::move( command._pMusic ) };
        if ( _pRetireQueue->tryEnqueue( retired ) == false )
            _retireOverflowCount.add(); // 큐가 찼다 — 이 스레드가 놓는다(감시 값)
    }

    void AudioEngine::render( float32* pOutput, uint32 frameCount )
    {
        if ( pOutput == nullptr )
            return;
        const uint32 channelCount = AudioChannelLayoutInfo::getChannelCount( _layout );
        if ( isInitialized() == false || _pMixer == nullptr )
        {
            Memory::set( pOutput, 0, static_cast<size_t>( frameCount ) * channelCount * sizeof( float32 ) );
            return;
        }

        uint32 written = 0;
        while ( written < frameCount )
        {
            if ( _blockCursor >= AudioBlockView::kBlockFrameCount )
            {
                renderBlock();
                _blockCursor = 0;
            }
            const uint32         copyFrames = MathUtil::min( frameCount - written, AudioBlockView::kBlockFrameCount - _blockCursor );
            const AudioBlockView block      = _blockOutput.makeView( AudioBlockView::kBlockFrameCount );
            // 장치 경계: 평면 블록을 교차 출력으로 바꾼다.
            for ( uint32 channelIndex = 0; channelIndex < channelCount; ++channelIndex )
            {
                const float32* pSource = block.getChannel( channelIndex ) + _blockCursor;
                float32*       pTarget = pOutput + static_cast<size_t>( written ) * channelCount + channelIndex;
                for ( uint32 frameIndex = 0; frameIndex < copyFrames; ++frameIndex )
                {
                    pTarget[static_cast<size_t>( frameIndex ) * channelCount] = pSource[frameIndex];
                }
            }
            written += copyFrames;
            _blockCursor += copyFrames;
        }
    }

    void AudioEngine::applyCommands()
    {
        _audioThread.assertHeld(); // 믹스를 도는 오디오 스레드에서, 또는 그 스레드를 멈춘 뒤(종료) 불린다
        // 칸 하나로 꺼내 적용한다 — 목록으로 통째로 가져가면 그 목록이 이 스레드에서 자란다(할당).
        while ( _pCommandQueue->dequeue( _applyingCommand ) )
        {
            applyCommand( _applyingCommand );
            retireCommandObjects( _applyingCommand );
        }
    }

    void AudioEngine::applyPlayClip( const Command& command )
    {
        _appliedPlayingID               = MathUtil::max( _appliedPlayingID, command._playingID.getValue() );
        const optional<uint32> busIndex = resolveBusIndex( command._name );
        if ( busIndex.has_value() == false )
            return;
        AudioVoiceSlot* pSlot = _voicePool.allocate( command._clipParams._priority, computeStealFadeFrames() );
        if ( pSlot == nullptr )
            return; // 더 낮은 우선순위도 없다 — 버린 수는 게시 상태로 나간다(오디오 스레드는 로그를 남기지 않는다)
        pSlot->_playingID        = command._playingID;
        pSlot->_clipPath         = command._path;
        pSlot->_busName          = command._name;
        pSlot->_busIndex         = *busIndex;
        pSlot->_volume           = AudioMath::dbToLinear( command._clipParams._volumeDb );
        pSlot->_pan              = command._clipParams._pan;
        pSlot->_pitchRatio       = AudioMath::semitonesToRatio( command._clipParams._pitchSemitones );
        pSlot->_fadeIn           = command._clipParams._fadeIn;
        pSlot->_loopMode         = command._clipParams._loopMode;
        pSlot->_emitterID        = command._clipParams._emitterID;
        pSlot->_attenuationName  = command._clipParams._attenuation;
        pSlot->_attenuationIndex = resolveAttenuationIndex( command._clipParams._attenuation );
        pSlot->_priority         = command._clipParams._priority;
        pSlot->_virtualMode      = command._clipParams._virtual;
        pSlot->_bWaitingForClip  = true;
        startWaitingVoice( *pSlot );
    }

    void AudioEngine::applySetEmitterParameter( const Command& command )
    {
        vector<EmitterParameter>& listParameter = _mapEmitter[command._emitterID]._listParameter;
        if ( EmitterParameter* pParameter = VectorUtil::findBy<&EmitterParameter::_name>( listParameter, command._name ) )
            pParameter->_value = command._value;
        else
            listParameter.push_back( EmitterParameter{ command._name, command._value } );
    }

    // 긴 케이스(클립 재생 · 에미터 파라미터)는 함수로, 스냅샷 · 버스 사용자 상태는 `AudioSnapshotMixer` 로 뺐고, 남은 것은 명령 종류마다 한두 줄인 switch 디스패처라 나누지 않는다.
    void AudioEngine::applyCommand( Command& command )
    {
        switch ( command._type )
        {
            case CommandType::PlayClip:
            {
                applyPlayClip( command );
                break;
            }
            case CommandType::PostEvent:
            {
                _appliedPlayingID = MathUtil::max( _appliedPlayingID, command._playingID.getValue() );
                applyPostEvent( command );
                break;
            }
            case CommandType::Stop:
            {
                stopVoices( command._playingID, AudioEmitterID{}, command._fade );
                break;
            }
            case CommandType::StopEmitter:
            {
                stopVoices( SoundPlayingID{}, command._emitterID, command._fade );
                break;
            }
            case CommandType::StopAll:
            {
                applyStopAll();
                break;
            }
            case CommandType::SetPaused:
            {
                for ( AudioVoiceSlot& slot : _voicePool )
                {
                    if ( slot._bInUse == false || slot._playingID != command._playingID )
                        continue;
                    slot._bPausedRequest = command._bFlag; // 게임 일시정지와는 블록이 합친다(`renderBlock`)
                    slot._voice.setPaused( command._bFlag || isBusHeldByGamePause( slot._busIndex ) );
                }
                for ( EventInstance& instance : _listInstance )
                {
                    if ( instance._bInUse && instance._playingID == command._playingID )
                        instance._bPaused = command._bFlag;
                }
                _musicPlayer.setPaused( command._playingID, command._bFlag );
                break;
            }
            case CommandType::SetGamePaused:
            {
                _bGamePaused = command._bFlag;
                break;
            }
            case CommandType::SetBusUserVolume:
            {
                _snapshotMixer.setBusUserVolume( *_pMixer, command._name, command._value );
                break;
            }
            case CommandType::SetBusMuted:
            {
                _snapshotMixer.setBusMuted( *_pMixer, command._name, command._bFlag );
                break;
            }
            case CommandType::SetBusSolo:
            {
                _snapshotMixer.setBusSolo( *_pMixer, command._name, command._bFlag );
                break;
            }
            case CommandType::ResetBusUserState:
            {
                _snapshotMixer.resetBusUserState( *_pMixer );
                break;
            }
            case CommandType::SwapMixer:
            {
                command._pMixer = applyMixer( std::move( command._pMixer ) ); // 옛 그래프를 명령에 실어 게임 스레드로 돌려보낸다
                break;
            }
            case CommandType::SetLibrary:
            {
                applySetLibrary( command );
                break;
            }
            case CommandType::SetRandomSeed:
            {
                _random.setSeed( command._seed );
                break;
            }
            case CommandType::SetListener:
            {
                _arrListener[command._index] = command._listener;
                break;
            }
            case CommandType::SetEmitter:
            {
                EmitterRecord& record       = _mapEmitter[command._emitterID];
                record._state._position     = command._position;
                record._state._velocity     = command._velocity;
                record._state._playbackRate = command._value;
                record._bRemoved            = false;
                break;
            }
            case CommandType::SetEmitterPropagation:
            {
                // 가림 · 회절은 엔진이 부드럽게 따라가고(`updateEmitters`), 겉보기 위치는 길이 바뀐 블록부터 쓴다.
                AudioEmitterState& state = _mapEmitter[command._emitterID]._state;
                state._occlusionTarget   = command._propagation._occlusion;
                state._diffractionTarget = command._propagation._diffraction;
                state._apparentPosition  = command._propagation._apparentPosition;
                state._bRedirected       = command._propagation._bRedirected;
                break;
            }
            case CommandType::SetEmitterParameter:
            {
                applySetEmitterParameter( command );
                break;
            }
            case CommandType::RemoveEmitter:
            {
                // 바로 지우지 않는다. 그 에미터의 원샷이 끝나기 전에 위치를 잃으면 2D 로 돌아가 크게 들린다.
                const auto it = _mapEmitter.find( command._emitterID );
                if ( it != _mapEmitter.end() )
                    it->second._bRemoved = true;
                break;
            }
            case CommandType::ShiftWorldOrigin:
            {
                // 지운 에미터(한 번짜리 소리)도 끝날 때까지 자리를 든다 — 씬이 다시 넣어 줄 수 없으므로 여기서 함께 옮긴다.
                for ( auto& entry : _mapEmitter )
                {
                    entry.second._state._position += command._position;
                    entry.second._state._apparentPosition += command._position;
                }
                for ( AudioListenerState& listener : _arrListener )
                {
                    listener._position += command._position;
                }
                break;
            }
            case CommandType::SetParameter:
            {
                ParameterState& parameter = _mapParameter[command._name];
                parameter._target         = MathUtil::clamp( command._value, parameter._minValue, parameter._maxValue );
                if ( parameter._seekSpeed <= 0.0f )
                    parameter._value = parameter._target;
                break;
            }
            case CommandType::StartSnapshot:
            {
                _snapshotMixer.startSnapshot( *_pMixer, command._name );
                break;
            }
            case CommandType::StopSnapshot:
            {
                _snapshotMixer.stopSnapshot( command._name );
                break;
            }
            case CommandType::StartMusic:
            {
                _appliedPlayingID = MathUtil::max( _appliedPlayingID, command._playingID.getValue() );
                _musicPlayer.start( *this, command._pMusic, command._playingID, command._fade, AudioBlockView::secondsToFrames( command._startOffset ) );
                break;
            }
            case CommandType::SetMusicSegment:
            {
                _musicPlayer.requestSegment( *this, command._name );
                break;
            }
            case CommandType::StopMusic:
            {
                _musicPlayer.stop( *this, command._fade );
                break;
            }
            case CommandType::SetSnapshotIntensity:
            {
                _snapshotMixer.setSnapshotIntensity( *_pMixer, command._name, command._value );
                break;
            }
        }
    }

    bool AudioEngine::isMusicVoice( const AudioVoiceSlot& slot, SoundPlayingID playingID, int32 segment )
    {
        return slot._bInUse && slot._playingID == playingID && ( segment == AudioMusicPlayer::kAnySegment || slot._musicSegment == segment );
    }

    bool AudioEngine::startMusicVoice( const AudioMusicVoiceRequest& request )
    {
        const optional<uint32> busIndex = resolveBusIndex( request._bus );
        if ( busIndex.has_value() == false )
            return false;
        AudioVoiceSlot* pSlot = _voicePool.allocate( kMusicVoicePriority, computeStealFadeFrames() );
        if ( pSlot == nullptr )
            return false;
        pSlot->_playingID       = request._playingID;
        pSlot->_clipPath        = request._clipPath;
        pSlot->_busName         = request._bus;
        pSlot->_busIndex        = *busIndex;
        pSlot->_musicSegment    = request._segment;
        pSlot->_musicLayer      = request._layer;
        pSlot->_musicGain       = request._gain;
        pSlot->_startFrame      = request._startFrame;
        pSlot->_fadeIn          = request._fadeIn;
        pSlot->_priority        = kMusicVoicePriority;
        pSlot->_virtualMode     = AudioVirtualMode::KeepReal; // 박을 지키려면 가상으로 빠지지 않는다
        pSlot->_loopMode        = request._loopMode;
        pSlot->_bPausedRequest  = _musicPlayer.isPauseRequested(); // 멈춘 음악에 예약한 구간은 이어 낼 때 함께 흐른다
        pSlot->_bWaitingForClip = true;
        startWaitingVoice( *pSlot );
        return true;
    }

    void AudioEngine::fadeMusicVoices( SoundPlayingID playingID, int32 segment, uint32 fadeFrames, uint32 delayFrames )
    {
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( isMusicVoice( slot, playingID, segment ) == false )
                continue;
            if ( slot._bWaitingForClip )
                AudioVoicePool::free( slot );
            else
                slot._voice.setFade( 0.0f, fadeFrames, delayFrames, true );
        }
    }

    void AudioEngine::freeMusicVoices( SoundPlayingID playingID, int32 segment )
    {
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( isMusicVoice( slot, playingID, segment ) )
                AudioVoicePool::free( slot );
        }
    }

    void AudioEngine::stepMusicLayerGains( SoundPlayingID playingID, float32 maxStep, const AudioMusicPlayer& player )
    {
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            const bool bLayeredMusicVoice = isMusicVoice( slot, playingID, AudioMusicPlayer::kAnySegment ) && slot._musicSegment >= 0 && slot._musicLayer >= 0;
            if ( bLayeredMusicVoice == false )
                continue;
            const float32 target = player.computeLayerGain( *this, slot._musicSegment, slot._musicLayer );
            const float32 delta  = target - slot._musicGain;
            slot._musicGain      = MathUtil::abs( delta ) <= maxStep ? target : slot._musicGain + ( delta > 0.0f ? maxStep : -maxStep );
        }
    }

    void AudioEngine::stopVoices( SoundPlayingID playingID, AudioEmitterID emitterID, Duration fadeSeconds )
    {
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( slot._bInUse == false )
                continue;
            const bool bMatches = ( playingID.isValid() && slot._playingID == playingID ) || ( emitterID.isValid() && slot._emitterID == emitterID );
            if ( bMatches == false )
                continue;
            Duration fade = fadeSeconds;
            if ( fade < Duration::zero() )
            {
                const bool bEvent = slot._instanceIndex.has_value() && _listInstance[*slot._instanceIndex]._pDesc != nullptr;
                fade              = bEvent ? _listInstance[*slot._instanceIndex]._pDesc->_fadeOut : Duration::zero();
            }
            const uint32 fadeFrames            = AudioBlockView::secondsToFrames( fade );
            const bool   bStopVoiceImmediately = slot._bWaitingForClip || fadeFrames == 0 || slot._bVirtual || slot._voice.isPaused(); // 멈춘 보이스는 페이드가 흐르지 않는다
            if ( bStopVoiceImmediately )
                AudioVoicePool::free( slot );
            else
                slot._voice.setFade( 0.0f, fadeFrames, 0, true );
        }
    }

    void AudioEngine::startWaitingVoice( AudioVoiceSlot& slot )
    {
        // 엔트리가 없으면 캐시를 비운 뒤다(`clear`) — 요청이 사라졌으니 실패와 같이 보이스를 놓는다. 예산 퇴출은 가장 오래 안 쓴
        // 클립부터 빼고 여기서 묻는 `findLoadState` 가 블록마다 이 엔트리를 맨 뒤로 올리므로, 다른 클립이 모두 재생 중이고 예산을 넘었을 때만 여기 닿는다.
        const optional<AsyncLoadState> state = _clipStore.findLoadState( slot._clipPath );
        if ( state.has_value() == false || *state == AsyncLoadState::Failed )
        {
            AudioVoicePool::free( slot );
            return;
        }
        shared_ptr<const AudioClipData> pClip = _clipStore.findClip( slot._clipPath );
        if ( pClip == nullptr )
            return;
        // 소리 그래프가 읽는 게임 파라미터는 로드한 라이브러리에 있어야 한다. 모르는 이름을 0 으로 읽지 않고 이 재생을 오류로 멈춘다.
        uint64 graphSeed = 0;
        if ( pClip->isGraph() )
        {
            for ( const hashed_string& parameterName : pClip->_pGraph->getParameterNames() )
            {
                if ( ContainerUtil::contains( _mapParameter, parameterName ) == false )
                {
                    SW_LOG_ERROR_ID( "AudioEngine.AudioGraphReadsGame", "Audio graph '%#' reads game parameter '%#', which no loaded event library declares", slot._clipPath.c_str(), parameterName.c_str() );
                    AudioVoicePool::free( slot );
                    return;
                }
            }
            graphSeed = _random.nextUint64(); // 그래프만 난수를 쓴다 — 파일 클립의 재생 순서가 바뀌지 않게
        }

        // 음악 레이어와 스팅어는 음악 시계의 정해진 프레임에 샘플 단위로 시작한다. 아직 이르면 그만큼 늦추고, 클립이 늦게 왔으면 그만큼 건너뛰어 박을 지킨다.
        const bool bScheduled = slot._musicSegment != constant::invalid_index::kInt32;
        uint32     delay      = 0;
        float64    skipFrames = 0.0;
        if ( bScheduled )
        {
            if ( slot._startFrame >= _musicFrameCount )
                delay = static_cast<uint32>( slot._startFrame - _musicFrameCount );
            else
                skipFrames = static_cast<float64>( _musicFrameCount - slot._startFrame ) * static_cast<float64>( pClip->_sampleRate ) / static_cast<float64>( AudioBlockView::kSampleRate );
        }
        slot._voice.start( std::move( pClip ), slot._loopMode, delay, bScheduled == false, graphSeed );
        if ( skipFrames > 0.0 )
            slot._voice.setPosition( skipFrames );
        slot._voice.setPaused( slot._bPausedRequest || isBusHeldByGamePause( slot._busIndex ) );
        if ( slot._fadeIn > Duration::zero() )
        {
            slot._voice.setFade( 0.0f, 0, 0, false );
            slot._voice.setFade( 1.0f, AudioBlockView::secondsToFrames( slot._fadeIn ), 0, false );
        }
        slot._bWaitingForClip = false;
    }

    optional<uint32> AudioEngine::resolveBusIndex( const hashed_string& bus ) const
    {
        // 이름이 있는데 지금 그래프에 없으면 다른 버스로 돌리지 않고 오류다.
        const hashed_string    target   = AudioEngineInternal::resolveBusName( bus );
        const optional<uint32> busIndex = _pMixer->findBusIndex( target );
        if ( busIndex.has_value() == false )
            SW_LOG_ERROR_ID( "AudioEngine.BusNotInMixer", "Bus '%#' is not in the current mixer - the voice is not played", target.c_str() );
        return busIndex;
    }

    void AudioEngine::updateEmitters()
    {
        // 한 극 추종: 블록마다 남은 차이의 (1 − e^(−블록/τ)) 만큼 다가간다.
        const float32 smoothing    = _pMixer->getDesc()._occlusion._smoothing.toSecondsFloat32();
        const float32 blockSeconds = AudioBlockView::kBlockSeconds;
        const float32 step         = smoothing <= 0.0f ? 1.0f : 1.0f - MathUtil::pow( MathUtil::kEuler, -blockSeconds / smoothing );
        for ( auto& entry : _mapEmitter )
        {
            AudioEmitterState& emitter = entry.second._state;
            emitter._occlusion += ( emitter._occlusionTarget - emitter._occlusion ) * step;
            emitter._diffraction += ( emitter._diffractionTarget - emitter._diffraction ) * step;
        }
    }

    void AudioEngine::updateVoiceTargets( AudioVoiceSlot& slot )
    {
        float32           volume    = slot._volume * slot._musicGain;
        AudioPanDirection direction = AudioPanDirection::makeStereoPan( slot._pan );
        float32           pitch     = slot._pitchRatio;
        float32           lowPassHz = AudioMath::kFilterOpenHz;
        slot._distance              = 0.0f;

        // 에미터 오브젝트의 시간 배율은 공간화 여부와 무관하다. 0 이면 음을 내지 않고 자리를 지키며, 음수(되감기)는 거꾸로 읽는다.
        float32 timeRate = 1.0f;
        if ( slot._emitterID.isValid() )
        {
            const auto itRate = _mapEmitter.find( slot._emitterID );
            if ( itRate != _mapEmitter.end() )
                timeRate = itRate->second._state._playbackRate;
        }

        const bool bSpatial = slot._attenuationIndex.has_value() && slot._emitterID.isValid();
        if ( bSpatial )
        {
            const auto it = _mapEmitter.find( slot._emitterID );
            if ( it != _mapEmitter.end() )
            {
                const AudioAttenuationDef& attenuation = _listAttenuation[*slot._attenuationIndex];
                // 리스너가 여럿이면 그래프의 `_listenerMix` 대로 합친다(기본은 가장 크게 들리는 리스너, 언리얼과 Wwise 의 "가장 가까운 리스너").
                AudioSpatialResult arrResult[kMaxListenerCount];
                uint32             listenerCount = 0;
                for ( const AudioListenerState& listener : _arrListener )
                {
                    if ( listener._bActive == false )
                        continue;
                    arrResult[listenerCount] = AudioSpatializer::compute( listener, it->second._state, attenuation, _pMixer->getDesc()._occlusion );
                    ++listenerCount;
                }
                const bool               bHaveListener = 0 < listenerCount;
                const AudioSpatialResult best          = AudioSpatializer::combineListeners( arrResult, listenerCount, _pMixer->getDesc()._listenerMix );
                if ( bHaveListener )
                {
                    volume *= best._gain;
                    // 공간화 방향 위에 재생 인자의 팬을 더한다(스테레오 결과는 두 팬의 합을 자른 것).
                    direction = best._direction;
                    direction.addPan( slot._pan );
                    pitch *= best._pitchRatio;
                    lowPassHz      = best._lowPassHz;
                    slot._distance = best._distance;
                }
            }
        }

        // 이벤트의 파라미터 곡선(RTPC)은 볼륨 dB 와 피치 반음은 더하고, 로우패스는 낮은 쪽을 쓴다.
        if ( slot._instanceIndex.has_value() )
        {
            const AudioEventDef* pEvent = _listInstance[*slot._instanceIndex]._pDesc;
            if ( pEvent != nullptr )
            {
                for ( const AudioParameterMapping& mapping : pEvent->_listParameterMap )
                {
                    const float32 output = *mapping._curve.evaluate( getParameterValue( slot._emitterID, mapping._parameter ) ); // AudioEventLibrary 검사가 빈 곡선을 거절했다
                    switch ( mapping._target )
                    {
                        case AudioParameterTarget::Volume:
                        {
                            volume *= AudioMath::dbToLinear( output );
                            break;
                        }
                        case AudioParameterTarget::Pitch:
                        {
                            pitch *= AudioMath::semitonesToRatio( output );
                            break;
                        }
                        case AudioParameterTarget::LowPass:
                        {
                            lowPassHz = MathUtil::min( lowPassHz, output );
                            break;
                        }
                    }
                }
            }
        }

        const AudioClipData* pClip = slot._voice.getClip();
        // shortcut: 스트리밍 · 그래프 클립은 거꾸로 읽지 못해 되감는 동안 그 자리에 멈춰 있다, 역재생이 필요한 긴 소리가 생기면 스트림 창에 뒤로 읽기를 더한다.
        const bool bForwardOnly = pClip != nullptr && ( pClip->isStreamed() || pClip->isGraph() );
        if ( bForwardOnly )
            timeRate = MathUtil::max( timeRate, 0.0f );
        if ( timeRate == 0.0f )
            volume = 0.0f;
        if ( pClip != nullptr )
            slot._voice.setPlaybackRate( static_cast<float64>( pClip->_sampleRate ) / static_cast<float64>( AudioBlockView::kSampleRate ) * static_cast<float64>( pitch * timeRate ) );
        // 소리 그래프의 노드 값은 이 에미터에서 본 게임 파라미터를 블록마다 받는다(이벤트 RTPC 와 같은 값, `AudioGraphDef.h`).
        const bool bGraphClip = pClip != nullptr && pClip->isGraph();
        if ( bGraphClip )
        {
            const vector<hashed_string>& listParameterName = pClip->_pGraph->getParameterNames();
            for ( uint32 inputIndex = 0; inputIndex < listParameterName.size(); ++inputIndex )
            {
                slot._voice.setGraphParameter( inputIndex, getParameterValue( slot._emitterID, listParameterName[inputIndex] ) );
            }
        }
        // 패닝은 보이스가 가는 버스의 레이아웃으로 한다(두 채널 버스의 3D 소리는 스테레오 팬, 출력이 바이노럴이어도 HRTF 없음).
        slot._voice.setTarget( volume, direction, _pMixer->getBusLayout( slot._busIndex ) );
        slot._voice.setLowPass( lowPassHz );
        // 들림은 보이스 자신의 게인(거리, 가림, 파라미터, 페이드 목표)이다. 버스 페이더는 넣지 않는다(음소거된 버스의 프리 페이더 센드가 살아 있어야 한다).
        slot._audibility = volume * slot._voice.getFadeTarget();
    }

    void AudioEngine::renderBlock()
    {
        applyCommands();
        updateParameters();
        _snapshotMixer.update( *_pMixer );
        updateEmitters();
        // 게임 일시정지는 음악 버스가 멈추는 그래프에서만 음악 시계를 세운다(기본 그래프의 음악 · UI 는 계속 난다).
        const optional<uint32> musicBus = _bGamePaused ? _pMixer->findBusIndex( _musicPlayer.getBus() ) : optional<uint32>{};
        _musicPlayer.setHeldByGamePause( musicBus.has_value() && isBusHeldByGamePause( *musicBus ) );
        _musicPlayer.update( *this );

        AudioMixer& mixer = *_pMixer;
        mixer.beginBlock( AudioBlockView::kBlockFrameCount );

        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( slot._bInUse == false )
                continue;
            if ( slot._bWaitingForClip )
            {
                startWaitingVoice( slot );
                if ( slot._bInUse == false || slot._bWaitingForClip )
                    continue;
            }
            slot._voice.setPaused( slot._bPausedRequest || isBusHeldByGamePause( slot._busIndex ) );
            updateVoiceTargets( slot );
        }
        _voicePool.selectRealVoices( AudioMath::dbToLinear( _pMixer->getDesc()._inaudibleDb ), _pMixer->getDesc()._maxRealVoiceCount );

        uint32 realCount    = 0;
        uint32 virtualCount = 0;
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( slot._bInUse == false || slot._bWaitingForClip )
                continue;
            if ( slot._bVirtual )
            {
                slot._voice.advanceVirtual( AudioBlockView::kBlockFrameCount );
                slot._bMixedLastBlock = false;
                ++virtualCount;
            }
            else
            {
                // 예산에서 밀린 보이스는 이번 블록에 0 으로 줄여 섞고 다음 블록에 가상이 된다(`AudioVoicePool::selectRealVoices`).
                if ( slot._bSilenceThisBlock )
                    slot._voice.silenceTarget();
                slot._voice.mix( mixer.getBusInput( slot._busIndex ) );
                slot._bMixedLastBlock = slot._bSilenceThisBlock == false;
                ++realCount;
            }
            if ( slot._voice.isFinished() )
                AudioVoicePool::free( slot );
        }
        updateInstances();
        sweepRemovedEmitters();

        const AudioBlockView output = _blockOutput.makeView( AudioBlockView::kBlockFrameCount );
        mixer.process( output );
        // 장치는 [-1, 1] 밖의 값을 감아 돌릴 수 있으므로 마지막에 자른다(리미터가 master 에 있으면 여기에 닿지 않는다).
        for ( uint32 channelIndex = 0; channelIndex < output._channelCount; ++channelIndex )
        {
            float32* pChannel = output.getChannel( channelIndex );
            for ( uint32 frameIndex = 0; frameIndex < output._frameCount; ++frameIndex )
            {
                pChannel[frameIndex] = MathUtil::clamp( pChannel[frameIndex], -1.0f, 1.0f );
            }
        }

        _renderedFrameCount += AudioBlockView::kBlockFrameCount;
        if ( _musicPlayer.isPaused() == false )
            _musicFrameCount += AudioBlockView::kBlockFrameCount;
        for ( EventInstance& instance : _listInstance )
        {
            if ( instance._bInUse && isInstanceHeld( instance ) == false )
                instance._elapsedFrameCount += AudioBlockView::kBlockFrameCount;
        }
        publishState( realCount, virtualCount );
    }

    uint32 AudioEngine::computeStealFadeFrames() const
    {
        if ( _pMixer == nullptr )
            return 0;
        return AudioBlockView::secondsToFrames( _pMixer->getDesc()._voiceStealFade );
    }

    void AudioEngine::sweepRemovedEmitters()
    {
        ContainerUtil::removeIf( _mapEmitter, [this]( const auto& entry )
        {
            if ( entry.second._bRemoved == false )
                return false;
            bool bInUse = false;
            for ( const AudioVoiceSlot& slot : _voicePool )
            {
                bInUse = bInUse || ( slot._bInUse && slot._emitterID == entry.first );
            }
            return bInUse == false;
        } );
    }

    void AudioEngine::publishState( uint32 realCount, uint32 virtualCount )
    {
        // 게시 자체의 비용을 측정한다(E6: 이벤트 창 사본이 인스턴스 × 보이스를 훑는다). 이번 값은 다음 블록의 상태에 실린다.
        const Stopwatch  publishStopwatch;
        AudioEngineStats stats;
        stats._publishNanoseconds     = _lastPublishNanoseconds;
        stats._peakPublishNanoseconds = _peakPublishNanoseconds;
        stats._renderedFrameCount     = _renderedFrameCount;
        stats._realVoiceCount         = realCount;
        stats._virtualVoiceCount      = virtualCount;
        _peakRealVoiceCount           = MathUtil::max( _peakRealVoiceCount, realCount );
        stats._peakRealVoiceCount     = _peakRealVoiceCount;
        stats._playedEventCount       = _playedEventCount;
        stats._droppedEventCount      = _droppedEventCount;
        stats._stolenVoiceCount       = _voicePool.getStolenCount();
        stats._droppedVoiceCount      = _voicePool.getDroppedCount();
        stats._hardStolenVoiceCount   = _voicePool.getHardStolenCount();
        if ( _pMixer != nullptr )
        {
            stats._maxVoiceCount     = _pMixer->getDesc()._maxVoiceCount;
            stats._maxRealVoiceCount = _pMixer->getDesc()._maxRealVoiceCount;
        }
        for ( const EventInstance& instance : _listInstance )
        {
            stats._instanceCount += instance._bInUse ? 1u : 0u;
        }

        _published.publish( stats, _musicPlayer.makeStatus( _musicFrameCount ), _appliedPlayingID, [this]( vector<SoundPlayingID>& listPlaying ) -> uint32
        {
            uint32 voiceCount = 0;
            for ( const AudioVoiceSlot& slot : _voicePool )
            {
                if ( slot._bInUse == false )
                    continue;
                ++voiceCount;
                listPlaying.push_back( slot._playingID );
            }
            return voiceCount;
        } );
        _published.publishBuses( [this]( vector<AudioBusStatus>& listStatus )
        {
            if ( _pMixer == nullptr )
                return;
            const uint32 busCount = _pMixer->getBusCount();
            for ( uint32 busIndex = 0; busIndex < busCount; ++busIndex )
            {
                AudioBusStatus status;
                status._name        = _pMixer->getBusName( busIndex );
                status._parentIndex = _pMixer->getBusParentIndex( busIndex );
                status._volumeDb    = _pMixer->getBusVolumeDb( busIndex );
                status._userVolume  = _pMixer->getBusUserVolume( busIndex );
                status._gain        = _pMixer->computeBusGain( busIndex );
                status._peak        = _pMixer->getBusPeak( busIndex );
                status._bMuted      = _pMixer->isBusMuted( busIndex );
                status._bSolo       = _pMixer->isBusSolo( busIndex );
                listStatus.push_back( status );
            }
        } );
        _published.publishInstances( [this]( vector<AudioInstanceStatus>& listStatus )
        {
            const float32 sampleRate = static_cast<float32>( AudioBlockView::kSampleRate );
            for ( const EventInstance& instance : _listInstance )
            {
                if ( instance._bInUse == false || instance._pDesc == nullptr )
                    continue;
                AudioInstanceStatus status;
                status._event          = instance._pDesc->_name;
                status._bus            = instance._pDesc->_bus;
                status._playingID      = instance._playingID;
                status._elapsedSeconds = static_cast<float32>( instance._elapsedFrameCount ) / sampleRate;
                status._bStopping      = instance._bStopping;
                bool    bUnknownEnd    = false;
                float32 remaining      = 0.0f;
                for ( const AudioVoiceSlot& slot : _voicePool )
                {
                    if ( slot._bInUse == false || slot._playingID != instance._playingID )
                        continue;
                    ++status._voiceCount;
                    status._virtualVoiceCount += slot._bVirtual ? 1u : 0u;
                    const AudioClipData* pClip           = slot._voice.getClip();
                    const bool           bClipEndUnknown = slot._loopMode == LoopMode::Loop || pClip == nullptr || pClip->_sampleRate == 0;
                    if ( bClipEndUnknown )
                    {
                        bUnknownEnd = true;
                        continue;
                    }
                    const float64 leftFrames = MathUtil::max( 0.0, static_cast<float64>( pClip->_frameCount ) - slot._voice.getPosition() );
                    const float32 pitch      = slot._pitchRatio > 0.0f ? slot._pitchRatio : 1.0f;
                    remaining                = MathUtil::max( remaining, static_cast<float32>( leftFrames / static_cast<float64>( pClip->_sampleRate ) ) / pitch );
                }
                status._remainingSeconds = bUnknownEnd ? -1.0f : remaining;
                listStatus.push_back( status );
            }
        } );
        _lastPublishNanoseconds = static_cast<uint64>( publishStopwatch.getElapsed().toNanoseconds() );
        _peakPublishNanoseconds = MathUtil::max( _peakPublishNanoseconds, _lastPublishNanoseconds );
    }

    float32 AudioEngine::getParameterValue( const hashed_string& name ) const
    {
        const auto it = _mapParameter.find( name );
        return it == _mapParameter.end() ? 0.0f : it->second._value;
    }

    void AudioEngine::applySetLibrary( Command& command )
    {
        // 갈아 내는 옛 라이브러리는 마지막 참조일 수 있다 — 아래 끝에서 명령에 실어 게임 스레드로 돌려보낸다(`retireCommandObjects`).
        shared_ptr<const AudioEventLibrary> pPrevious;
        const LibraryMap::iterator          found = _mapLibrary.find( command._name );
        if ( found != _mapLibrary.end() )
        {
            pPrevious = std::move( found->second );
            if ( command._pLibrary == nullptr )
                _mapLibrary.erase( found );
            else
                found->second = command._pLibrary;
        }
        else if ( command._pLibrary != nullptr )
        {
            _mapLibrary.emplace( command._name, command._pLibrary );
        }

        if ( command._pLibrary != nullptr )
            applyLibraryParameters( *command._pLibrary );
        rebuildEventTable();
        rebuildAttenuationTable();
        command._pLibrary = std::move( pPrevious ); // 새 라이브러리는 표가 쥔다 — 명령의 사본 대신 옛 것을 돌려보낸다
    }

    void AudioEngine::applyLibraryParameters( const AudioEventLibrary& library )
    {
        for ( const AudioParameterDef& desc : library._listParameter )
        {
            const bool      bNew      = ContainerUtil::contains( _mapParameter, desc._name ) == false;
            ParameterState& parameter = _mapParameter[desc._name];
            parameter._minValue       = desc._minValue;
            parameter._maxValue       = desc._maxValue;
            parameter._seekSpeed      = desc._seekSpeed;
            if ( bNew )
            {
                parameter._value  = desc._defaultValue;
                parameter._target = desc._defaultValue;
            }
            parameter._value  = MathUtil::clamp( parameter._value, desc._minValue, desc._maxValue );
            parameter._target = MathUtil::clamp( parameter._target, desc._minValue, desc._maxValue );
        }
    }

    void AudioEngine::applyStopAll()
    {
        _musicPlayer.stop( *this, Duration::zero() );
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( slot._bInUse )
                AudioVoicePool::free( slot );
        }
        for ( EventInstance& instance : _listInstance )
        {
            instance = EventInstance{};
        }
        // 쿨다운 · 순차 커서 · 무작위 기억도 앞 게임의 것이다 — 라이브러리와 설명자는 둔다.
        for ( auto& entry : _mapEventState )
        {
            EventState fresh{};
            fresh._pLibrary = entry.second._pLibrary;
            fresh._pDesc    = entry.second._pDesc;
            entry.second    = std::move( fresh );
        }
        _random = DeterministicRandom64{}; // 무작위로 고른 클립이 자막을 정한다 — 앞 게임이 쓴 만큼 밀린 채 시작하지 않는다
        _snapshotMixer.clearSnapshots();
        _mapParameter.clear();
        for ( const auto& entry : _mapLibrary )
        {
            applyLibraryParameters( *entry.second );
        }
    }

    void AudioEngine::rebuildEventTable()
    {
        for ( auto& entry : _mapEventState )
        {
            entry.second._pDesc = nullptr;
            entry.second._pLibrary.reset();
        }
        for ( const auto& libraryEntry : _mapLibrary )
        {
            for ( const AudioEventDef& event : libraryEntry.second->_listEvent )
            {
                EventState& state = _mapEventState[event._name];
                state._pDesc      = &event;
                state._pLibrary   = libraryEntry.second;
            }
        }
    }

    void AudioEngine::rebuildAttenuationTable()
    {
        _listAttenuation = _pMixer->getDesc()._listAttenuation;
        for ( const auto& libraryEntry : _mapLibrary )
        {
            for ( const AudioAttenuationDef& attenuation : libraryEntry.second->_listAttenuation )
            {
                _listAttenuation.push_back( attenuation );
            }
        }
        for ( AudioVoiceSlot& slot : _voicePool )
        {
            if ( slot._bInUse )
                slot._attenuationIndex = resolveAttenuationIndex( slot._attenuationName );
        }
    }

    optional<uint32> AudioEngine::resolveAttenuationIndex( const hashed_string& name ) const
    {
        if ( name.empty() )
            return nullopt;
        return VectorUtil::findIndexBy<&AudioAttenuationDef::_name, uint32>( _listAttenuation, name );
    }

    optional<uint32> AudioEngine::allocateInstance()
    {
        for ( size_t instanceIndex = 0; instanceIndex < _listInstance.size(); ++instanceIndex )
        {
            if ( _listInstance[instanceIndex]._bInUse == false )
            {
                _listInstance[instanceIndex]         = EventInstance{};
                _listInstance[instanceIndex]._bInUse = true;
                return static_cast<uint32>( instanceIndex );
            }
        }
        return nullopt;
    }

    optional<uint32> AudioEngine::findStealVictim( const AudioEventDef& event, uint32& outLiveCount ) const
    {
        outLiveCount = 0;
        optional<uint32> victimIndex;
        for ( size_t instanceIndex = 0; instanceIndex < _listInstance.size(); ++instanceIndex )
        {
            const EventInstance& instance                = _listInstance[instanceIndex];
            const bool           bNotLiveInstanceOfEvent = instance._bInUse == false || instance._bStopping || instance._pDesc == nullptr || instance._pDesc->_name != event._name;
            if ( bNotLiveInstanceOfEvent )
                continue;
            ++outLiveCount;
            if ( victimIndex.has_value() == false )
            {
                victimIndex = static_cast<uint32>( instanceIndex );
                continue;
            }
            const EventInstance& victim  = _listInstance[*victimIndex];
            bool                 bBetter = false;
            switch ( event._steal )
            {
                case AudioStealPolicy::Reject:
                {
                    break;
                }
                case AudioStealPolicy::Oldest:
                {
                    bBetter = instance._startFrame < victim._startFrame || ( instance._startFrame == victim._startFrame && instance._playingID < victim._playingID );
                    break;
                }
                case AudioStealPolicy::Quietest:
                {
                    bBetter = instance._audibility < victim._audibility;
                    break;
                }
                case AudioStealPolicy::Farthest:
                {
                    bBetter = instance._distance > victim._distance;
                    break;
                }
            }
            if ( bBetter )
                victimIndex = static_cast<uint32>( instanceIndex );
        }
        return victimIndex;
    }

    bool AudioEngine::tryAcceptEvent( const EventState& state, const AudioEventDef& event )
    {
        // 쿨다운은 오디오 시각(렌더한 프레임)으로 측정한다.
        const uint64 cooldownFrames = AudioBlockView::secondsToFrames( event._cooldown );
        const bool   bInCooldown    = cooldownFrames > 0 && state._bPostedOnce && _renderedFrameCount - state._lastPostFrame < cooldownFrames;
        if ( bInCooldown )
        {
            ++_droppedEventCount;
            return false;
        }

        // 동시 재생 상한과 뺏기다(Wwise 의 Playback Limit, 언리얼의 Sound Concurrency).
        if ( event._maxInstances > 0 )
        {
            uint32                 liveCount{ 0 };
            const optional<uint32> victimIndex = findStealVictim( event, liveCount );
            if ( liveCount >= event._maxInstances )
            {
                if ( event._steal == AudioStealPolicy::Reject || victimIndex.has_value() == false )
                {
                    ++_droppedEventCount;
                    return false;
                }
                EventInstance& victim = _listInstance[*victimIndex];
                victim._bStopping     = true;
                stopVoices( victim._playingID, AudioEmitterID{}, event._fadeOut );
            }
        }
        return true;
    }

    void AudioEngine::pickEventClips( EventState& inoutState, const AudioEventDef& event, uint32& outFirstClip, uint32& outPickCount )
    {
        const uint32 clipCount = static_cast<uint32>( event._listClip.size() );
        outFirstClip           = 0;
        outPickCount           = 1;
        switch ( event._container )
        {
            case AudioContainerType::Random:
            {
                // 가중치로 하나를 고른다. 바로 앞에 낸 것은 뺀다 — 뺄 때 가중치 있는 다른 클립이 남을 때만. 가중치 0 은 뽑지 않는다.
                float32 total = 0.0f;
                for ( const AudioClipEntry& clip : event._listClip )
                {
                    total += clip._weight;
                }
                const optional<uint32> last      = inoutState._lastRandomIndex;
                const bool             bSkipLast = event._bAvoidRepeat && last.has_value() && *last < clipCount && event._listClip[*last]._weight < total;
                float32                pick      = _random.nextFloat() * ( bSkipLast ? total - event._listClip[*last]._weight : total );
                for ( uint32 clipIndex = 0; clipIndex < clipCount; ++clipIndex )
                {
                    const float32 weight   = event._listClip[clipIndex]._weight;
                    const bool    bSkipped = bSkipLast && clipIndex == *last;
                    if ( weight <= 0.0f || bSkipped )
                        continue;
                    outFirstClip = clipIndex;
                    pick -= weight;
                    if ( pick < 0.0f )
                        break;
                }
                inoutState._lastRandomIndex = outFirstClip;
                break;
            }
            case AudioContainerType::Sequence:
            {
                outFirstClip               = inoutState._sequenceCursor % clipCount;
                inoutState._sequenceCursor = ( outFirstClip + 1 ) % clipCount;
                break;
            }
            case AudioContainerType::Layer:
            {
                outFirstClip = 0;
                outPickCount = clipCount;
                break;
            }
        }
    }

    void AudioEngine::applyPostEvent( const Command& command )
    {
        const auto stateIt = _mapEventState.find( command._name );
        if ( stateIt == _mapEventState.end() || stateIt->second._pDesc == nullptr )
            return;
        EventState&            state    = stateIt->second;
        const AudioEventDef&   event    = *state._pDesc;
        const optional<uint32> busIndex = resolveBusIndex( event._bus );
        if ( busIndex.has_value() == false )
            return;
        if ( tryAcceptEvent( state, event ) == false )
            return;

        const optional<uint32> instanceIndex = allocateInstance();
        if ( instanceIndex.has_value() == false )
        {
            ++_droppedEventCount;
            return;
        }
        ++_playedEventCount;
        state._bPostedOnce   = true;
        state._lastPostFrame = _renderedFrameCount;

        EventInstance& instance = _listInstance[*instanceIndex];
        instance._pLibrary      = state._pLibrary;
        instance._pDesc         = &event;
        instance._busIndex      = busIndex;
        instance._playingID     = command._playingID;
        instance._emitterID     = command._emitterID;
        instance._startFrame    = _renderedFrameCount;

        // 재생 한 번의 볼륨과 피치다(레이어 보이스는 같은 값을 나눠 쓴다).
        const float32 volumeDb  = _random.nextRange( event._volumeDbMin, event._volumeDbMax );
        const float32 semitones = _random.nextRange( event._pitchMin, event._pitchMax );

        uint32 firstClip = 0;
        uint32 pickCount = 1;
        pickEventClips( state, event, firstClip, pickCount );

        const optional<uint32> attenuationIndex = resolveAttenuationIndex( event._attenuation );
        for ( uint32 pickIndex = 0; pickIndex < pickCount; ++pickIndex )
        {
            const AudioClipEntry& clip  = event._listClip[firstClip + pickIndex];
            AudioVoiceSlot*       pSlot = _voicePool.allocate( event._priority, computeStealFadeFrames() );
            if ( pSlot == nullptr )
                break; // 더 낮은 우선순위도 없다 — 버린 수는 게시 상태로 나간다
            pSlot->_playingID        = command._playingID;
            pSlot->_emitterID        = command._emitterID;
            pSlot->_clipPath         = clip._path.getKey();
            pSlot->_busName          = event._bus;
            pSlot->_busIndex         = *busIndex;
            pSlot->_attenuationName  = event._attenuation;
            pSlot->_attenuationIndex = attenuationIndex;
            pSlot->_instanceIndex    = instanceIndex;
            pSlot->_volume           = AudioMath::dbToLinear( volumeDb + clip._volumeDb );
            pSlot->_pitchRatio       = AudioMath::semitonesToRatio( semitones );
            pSlot->_fadeIn           = event._fadeIn;
            pSlot->_priority         = event._priority;
            pSlot->_virtualMode      = event._virtual;
            pSlot->_loopMode         = event._loopMode;
            pSlot->_bWaitingForClip  = true;
            startWaitingVoice( *pSlot );
            // 자막은 버려지지 않고 보이스를 얻은 클립만 낸다 — 쿨다운 · 상한으로 버린 재생은 위에서 이미 돌아갔다.
            if ( clip._subtitleKey.empty() == false )
                _published.addSubtitleCue( AudioSubtitleCue{ event._subtitleSpeakerKey, clip._subtitleKey, command._playingID, _pMixer->shouldPlayInGamePause( pSlot->_busIndex ) } );
        }
    }

    void AudioEngine::updateParameters()
    {
        const float32 step = AudioBlockView::kBlockSeconds;
        for ( auto& entry : _mapParameter )
        {
            ParameterState& parameter = entry.second;
            if ( parameter._value == parameter._target )
                continue;
            const float32 maxMove = parameter._seekSpeed * step;
            const float32 delta   = parameter._target - parameter._value;
            if ( parameter._seekSpeed <= 0.0f || MathUtil::abs( delta ) <= maxMove )
                parameter._value = parameter._target;
            else
                parameter._value += delta > 0.0f ? maxMove : -maxMove;
        }
    }

    float32 AudioEngine::getParameterValue( AudioEmitterID emitterID, const hashed_string& name ) const
    {
        if ( emitterID.isValid() )
        {
            const auto emitterIt = _mapEmitter.find( emitterID );
            if ( emitterIt != _mapEmitter.end() )
            {
                if ( const EmitterParameter* pParameter = VectorUtil::findBy<&EmitterParameter::_name>( emitterIt->second._listParameter, name ) )
                    return pParameter->_value;
            }
        }
        return getParameterValue( name );
    }

    void AudioEngine::updateInstances()
    {
        for ( EventInstance& instance : _listInstance )
        {
            instance._audibility = -1.0f;
            instance._distance   = MathUtil::kMaxFloat;
        }
        for ( const AudioVoiceSlot& slot : _voicePool )
        {
            if ( slot._bInUse == false || slot._instanceIndex.has_value() == false )
                continue;
            EventInstance& instance = _listInstance[*slot._instanceIndex];
            instance._audibility    = MathUtil::max( instance._audibility, slot._audibility );
            instance._distance      = MathUtil::min( instance._distance, slot._distance );
        }
        for ( EventInstance& instance : _listInstance )
        {
            if ( instance._bInUse && instance._audibility < 0.0f )
                instance = EventInstance{};
        }
    }
} // namespace sw
