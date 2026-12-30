#include "pch.h"

#include "Engine/Audio/AudioEventState.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Audio/Asset/AudioClipData.h"
#include "Engine/Audio/Asset/AudioEventLibrary.h"
#include "Engine/Audio/AudioBlockBuffer.h"
#include "Engine/Audio/AudioPublishedState.h"
#include "Engine/Audio/Mix/AudioMixer.h"
#include "Engine/Audio/Mix/AudioMixerDef.h"
#include "Engine/Audio/Voice/AudioVoicePool.h"

namespace sw
{
    AudioEventState::AudioEventState( AudioVoicePool& voicePool )
        : _voicePool{ voicePool }
        , _mapLibrary{}
        , _mapEvent{}
        , _listInstance{}
        , _mapParameter{}
        , _mapEmitter{}
        , _playedEventCount{ 0 }
        , _droppedEventCount{ 0 }
    {
    }

    void AudioEventState::reset( uint32 instanceCount )
    {
        _listInstance.clear();
        _listInstance.resize( instanceCount );
    }

    void AudioEventState::clear()
    {
        _listInstance.clear();
        _mapLibrary.clear();
        _mapEvent.clear();
        _mapEmitter.clear();
        _mapParameter.clear();
    }

    void AudioEventState::applyMixer( const AudioMixer& mixer )
    {
        for ( EventInstance& instance : _listInstance )
        {
            if ( instance._bInUse )
                instance._busIndex = mixer.findBusIndex( instance._pDesc->_bus ); // 새 그래프에 없으면 비어 일시정지에 묶이지 않는다
        }
        if ( _listInstance.size() < mixer.getDesc()._maxVoiceCount )
            _listInstance.resize( mixer.getDesc()._maxVoiceCount );
    }

    void AudioEventState::resetPlayback()
    {
        for ( EventInstance& instance : _listInstance )
        {
            instance = EventInstance{};
        }
        // 쿨다운 · 순차 커서 · 무작위 기억도 앞 게임의 것이다 — 라이브러리와 설명자는 둔다.
        for ( auto& entry : _mapEvent )
        {
            EventRecord fresh{};
            fresh._pLibrary = entry.second._pLibrary;
            fresh._pDesc    = entry.second._pDesc;
            entry.second    = std::move( fresh );
        }
        _mapParameter.clear();
        for ( const auto& entry : _mapLibrary )
        {
            applyLibraryParameters( *entry.second );
        }
    }

    shared_ptr<const AudioEventLibrary> AudioEventState::setLibrary( const hashed_string& name, shared_ptr<const AudioEventLibrary> pLibrary )
    {
        const AudioEventLibrary* const      pAdded = pLibrary.get();
        shared_ptr<const AudioEventLibrary> pPrevious;
        const LibraryMap::iterator          found = _mapLibrary.find( name );
        if ( found != _mapLibrary.end() )
        {
            pPrevious = std::move( found->second );
            if ( pAdded == nullptr )
                _mapLibrary.erase( found );
            else
                found->second = std::move( pLibrary );
        }
        else if ( pAdded != nullptr )
        {
            _mapLibrary.emplace( name, std::move( pLibrary ) );
        }

        if ( pAdded != nullptr )
            applyLibraryParameters( *pAdded );
        rebuildEventTable();
        return pPrevious;
    }

    void AudioEventState::applyLibraryParameters( const AudioEventLibrary& library )
    {
        for ( const AudioParameterDef& desc : library._listParameter )
        {
            const bool      bNew      = hasParameter( desc._name ) == false;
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

    void AudioEventState::rebuildEventTable()
    {
        for ( auto& entry : _mapEvent )
        {
            entry.second._pDesc = nullptr;
            entry.second._pLibrary.reset();
        }
        for ( const auto& libraryEntry : _mapLibrary )
        {
            for ( const AudioEventDef& event : libraryEntry.second->_listEvent )
            {
                EventRecord& record = _mapEvent[event._name];
                record._pDesc       = &event;
                record._pLibrary    = libraryEntry.second;
            }
        }
    }

    AudioEventState::EventRecord* AudioEventState::findEvent( const hashed_string& name )
    {
        const auto it = _mapEvent.find( name );
        return it != _mapEvent.end() && it->second._pDesc != nullptr ? &it->second : nullptr;
    }

    optional<AudioEventState::EventPlayback> AudioEventState::postEvent( EventRecord& inoutRecord, SoundPlayingID playingID, uint32 busIndex, uint64 renderedFrameCount,
                                                                         DeterministicRandom64& inoutRandom )
    {
        if ( tryAcceptEvent( inoutRecord, renderedFrameCount ) == false )
            return nullopt;
        const optional<uint32> instanceIndex = allocateInstance();
        if ( instanceIndex.has_value() == false )
        {
            ++_droppedEventCount;
            return nullopt;
        }
        ++_playedEventCount;
        inoutRecord._bPostedOnce   = true;
        inoutRecord._lastPostFrame = renderedFrameCount;

        EventInstance& instance = _listInstance[*instanceIndex];
        instance._pLibrary      = inoutRecord._pLibrary;
        instance._pDesc         = inoutRecord._pDesc;
        instance._busIndex      = busIndex;
        instance._playingID     = playingID;
        instance._startFrame    = renderedFrameCount;

        const AudioEventDef&    event = *inoutRecord._pDesc;
        optional<EventPlayback> playback{ std::in_place };
        playback->_instanceIndex = *instanceIndex;
        playback->_volumeDb      = inoutRandom.nextRange( event._volumeDbMin, event._volumeDbMax );
        playback->_semitones     = inoutRandom.nextRange( event._pitchMin, event._pitchMax );
        pickClips( inoutRecord, inoutRandom, *playback );
        return playback;
    }

    bool AudioEventState::tryAcceptEvent( const EventRecord& record, uint64 renderedFrameCount )
    {
        // 쿨다운은 오디오 시각(렌더한 프레임)으로 측정한다.
        const AudioEventDef& event          = *record._pDesc;
        const uint64         cooldownFrames = AudioBlockView::secondsToFrames( event._cooldown );
        const bool           bInCooldown    = cooldownFrames > 0 && record._bPostedOnce && renderedFrameCount - record._lastPostFrame < cooldownFrames;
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

    optional<uint32> AudioEventState::findStealVictim( const AudioEventDef& event, uint32& outLiveCount ) const
    {
        outLiveCount = 0;
        optional<uint32> victimIndex;
        for ( size_t instanceIndex = 0; instanceIndex < _listInstance.size(); ++instanceIndex )
        {
            const EventInstance& instance                = _listInstance[instanceIndex];
            const bool           bNotLiveInstanceOfEvent = instance._bInUse == false || instance._bStopping || instance._pDesc->_name != event._name;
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

    void AudioEventState::pickClips( EventRecord& inoutRecord, DeterministicRandom64& inoutRandom, EventPlayback& outPlayback )
    {
        const AudioEventDef& event     = *inoutRecord._pDesc;
        const uint32         clipCount = static_cast<uint32>( event._listClip.size() );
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
                const optional<uint32> last      = inoutRecord._lastRandomIndex;
                const bool             bSkipLast = event._bAvoidRepeat && last.has_value() && *last < clipCount && event._listClip[*last]._weight < total;
                float32                pick      = inoutRandom.nextFloat() * ( bSkipLast ? total - event._listClip[*last]._weight : total );
                for ( uint32 clipIndex = 0; clipIndex < clipCount; ++clipIndex )
                {
                    const float32 weight   = event._listClip[clipIndex]._weight;
                    const bool    bSkipped = bSkipLast && clipIndex == *last;
                    if ( weight <= 0.0f || bSkipped )
                        continue;
                    outPlayback._firstClip = clipIndex;
                    pick -= weight;
                    if ( pick < 0.0f )
                        break;
                }
                inoutRecord._lastRandomIndex = outPlayback._firstClip;
                break;
            }
            case AudioContainerType::Sequence:
            {
                outPlayback._firstClip      = inoutRecord._sequenceCursor % clipCount;
                inoutRecord._sequenceCursor = ( outPlayback._firstClip + 1 ) % clipCount;
                break;
            }
            case AudioContainerType::Layer:
            {
                outPlayback._clipCount = clipCount;
                break;
            }
        }
    }

    optional<uint32> AudioEventState::allocateInstance()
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

    void AudioEventState::stopVoices( SoundPlayingID playingID, AudioEmitterID emitterID, Duration fadeSeconds )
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
                const AudioEventDef* const pEvent = findVoiceEvent( slot );
                fade                              = pEvent != nullptr ? pEvent->_fadeOut : Duration::zero();
            }
            const uint32 fadeFrames            = AudioBlockView::secondsToFrames( fade );
            const bool   bStopVoiceImmediately = slot._bWaitingForClip || fadeFrames == 0 || slot._bVirtual || slot._voice.isPaused(); // 멈춘 보이스는 페이드가 흐르지 않는다
            if ( bStopVoiceImmediately )
                AudioVoicePool::free( slot );
            else
                slot._voice.setFade( 0.0f, fadeFrames, 0, true );
        }
    }

    void AudioEventState::setPaused( SoundPlayingID playingID, bool bPaused )
    {
        for ( EventInstance& instance : _listInstance )
        {
            if ( instance._bInUse && instance._playingID == playingID )
                instance._bPaused = bPaused;
        }
    }

    const AudioEventDef* AudioEventState::findVoiceEvent( const AudioVoiceSlot& slot ) const
    {
        return slot._instanceIndex.has_value() ? _listInstance[*slot._instanceIndex]._pDesc : nullptr;
    }

    void AudioEventState::updateInstances()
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

    void AudioEventState::advanceInstances( const AudioMixer& mixer, bool bGamePaused )
    {
        for ( EventInstance& instance : _listInstance )
        {
            const bool bHeldByGamePause = bGamePaused && instance._busIndex.has_value() && mixer.shouldPlayInGamePause( *instance._busIndex ) == false;
            const bool bRunning         = instance._bInUse && instance._bPaused == false && bHeldByGamePause == false;
            if ( bRunning )
                instance._elapsedFrameCount += AudioBlockView::kBlockFrameCount;
        }
    }

    uint32 AudioEventState::countInstances() const
    {
        uint32 instanceCount = 0;
        for ( const EventInstance& instance : _listInstance )
        {
            instanceCount += instance._bInUse ? 1u : 0u;
        }
        return instanceCount;
    }

    void AudioEventState::collectInstanceStatuses( vector<AudioInstanceStatus>& outListStatus ) const
    {
        const float32 sampleRate = static_cast<float32>( AudioBlockView::kSampleRate );
        for ( const EventInstance& instance : _listInstance )
        {
            if ( instance._bInUse == false )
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
            outListStatus.push_back( status );
        }
    }

    void AudioEventState::setEmitter( AudioEmitterID emitterID, const float3& position, const float3& velocity, float32 playbackRate )
    {
        EmitterRecord& record       = _mapEmitter[emitterID];
        record._state._position     = position;
        record._state._velocity     = velocity;
        record._state._playbackRate = playbackRate;
        record._bRemoved            = false;
    }

    void AudioEventState::setEmitterPropagation( AudioEmitterID emitterID, const AudioPropagation& propagation )
    {
        AudioEmitterState& state = _mapEmitter[emitterID]._state;
        state._occlusionTarget   = propagation._occlusion;
        state._diffractionTarget = propagation._diffraction;
        state._apparentPosition  = propagation._apparentPosition;
        state._bRedirected       = propagation._bRedirected;
    }

    void AudioEventState::setEmitterParameter( AudioEmitterID emitterID, const hashed_string& name, float32 value )
    {
        vector<EmitterParameter>& listParameter = _mapEmitter[emitterID]._listParameter;
        if ( EmitterParameter* pParameter = VectorUtil::findBy<&EmitterParameter::_name>( listParameter, name ) )
            pParameter->_value = value;
        else
            listParameter.push_back( EmitterParameter{ name, value } );
    }

    void AudioEventState::removeEmitter( AudioEmitterID emitterID )
    {
        const auto it = _mapEmitter.find( emitterID );
        if ( it != _mapEmitter.end() )
            it->second._bRemoved = true;
    }

    void AudioEventState::shiftEmitters( const float3& delta )
    {
        for ( auto& entry : _mapEmitter )
        {
            entry.second._state._position += delta;
            entry.second._state._apparentPosition += delta;
        }
    }

    void AudioEventState::updateEmitters( Duration smoothing )
    {
        // 한 극 추종: 블록마다 남은 차이의 (1 − e^(−블록/τ)) 만큼 다가간다.
        const float32 smoothingSeconds = smoothing.toSecondsFloat32();
        const float32 step             = smoothingSeconds <= 0.0f ? 1.0f : 1.0f - MathUtil::pow( MathUtil::kEuler, -AudioBlockView::kBlockSeconds / smoothingSeconds );
        for ( auto& entry : _mapEmitter )
        {
            AudioEmitterState& emitter = entry.second._state;
            emitter._occlusion += ( emitter._occlusionTarget - emitter._occlusion ) * step;
            emitter._diffraction += ( emitter._diffractionTarget - emitter._diffraction ) * step;
        }
    }

    void AudioEventState::sweepRemovedEmitters()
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

    const AudioEmitterState* AudioEventState::findEmitter( AudioEmitterID emitterID ) const
    {
        const auto it = _mapEmitter.find( emitterID );
        return it != _mapEmitter.end() ? &it->second._state : nullptr;
    }

    void AudioEventState::setParameter( const hashed_string& name, float32 value )
    {
        ParameterState& parameter = _mapParameter[name];
        parameter._target         = MathUtil::clamp( value, parameter._minValue, parameter._maxValue );
        if ( parameter._seekSpeed <= 0.0f )
            parameter._value = parameter._target;
    }

    void AudioEventState::updateParameters()
    {
        for ( auto& entry : _mapParameter )
        {
            ParameterState& parameter = entry.second;
            if ( parameter._value == parameter._target )
                continue;
            const float32 maxMove = parameter._seekSpeed * AudioBlockView::kBlockSeconds;
            const float32 delta   = parameter._target - parameter._value;
            if ( parameter._seekSpeed <= 0.0f || MathUtil::abs( delta ) <= maxMove )
                parameter._value = parameter._target;
            else
                parameter._value += delta > 0.0f ? maxMove : -maxMove;
        }
    }

    bool AudioEventState::hasParameter( const hashed_string& name ) const
    {
        return ContainerUtil::contains( _mapParameter, name );
    }

    float32 AudioEventState::getParameterValue( const hashed_string& name ) const
    {
        const auto it = _mapParameter.find( name );
        return it == _mapParameter.end() ? 0.0f : it->second._value;
    }

    float32 AudioEventState::getParameterValue( AudioEmitterID emitterID, const hashed_string& name ) const
    {
        const auto it = _mapEmitter.find( emitterID );
        if ( it != _mapEmitter.end() )
        {
            if ( const EmitterParameter* pParameter = VectorUtil::findBy<&EmitterParameter::_name>( it->second._listParameter, name ) )
                return pParameter->_value;
        }
        return getParameterValue( name );
    }
} // namespace sw
