#include "pch.h"

#include "Engine/Audio/Component/AudioEmitterComponent.h"

#include "Engine/Audio/AudioEngine.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    AudioEmitterComponent::AudioEmitterComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _lastAudioPosition{}
        , _seenTransformVersion{ 0 }
        , _bPlayOnBeginPlay{ SW_TRUE }
        , _bStopOnEndPlay{ SW_TRUE }
        , _bOcclusion{ SW_TRUE }
        , _bHeardThroughLink{ SW_FALSE }
        , _sceneAudioSubscription{}
    {
    }

    void AudioEmitterComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _sceneAudioSubscription = manager.getSubsystem<sw::SceneAudioSubsystem>().addEmitter( this );
    }

    void AudioEmitterComponent::onUnregister( GameObjectManager& manager )
    {
        _sceneAudioSubscription.reset();
        SceneComponent::onUnregister( manager );
    }

    void AudioEmitterComponent::onBeginPlay()
    {
        SceneComponent::onBeginPlay();
        if ( _bPlayOnBeginPlay && _event.empty() == false )
            (void)post( _event );
    }

    void AudioEmitterComponent::onEndPlay()
    {
        if ( _bStopOnEndPlay )
            stopAll( ISoundPlayer::kEventFade );
        SceneComponent::onEndPlay();
    }

    void AudioEmitterComponent::onOwnerActiveInHierarchyChanged()
    {
        SceneComponent::onOwnerActiveInHierarchyChanged();
        if ( hasBegunPlay() == false || isPendingDestroy() )
            return;
        if ( isActiveInHierarchy() == false )
            stopAll( Duration::zero() );
        else if ( _bPlayOnBeginPlay && _event.empty() == false )
            (void)post( _event );
    }

    AudioEngine* AudioEmitterComponent::findAudioEngine() const
    {
        const GameObjectManager* pManager = findManager();
        return pManager != nullptr ? pManager->getSubsystem<sw::SceneAudioSubsystem>().findAudioEngine() : nullptr;
    }

    void AudioEmitterComponent::onWorldOriginShifted( const float3& delta )
    {
        if ( _lastAudioPosition.has_value() )
            *_lastAudioPosition += delta;
    }

    SoundPlayingID AudioEmitterComponent::post( const hashed_string& eventName )
    {
        AudioEngine* pEngine = findAudioEngine();
        if ( pEngine == nullptr )
            return SoundPlayingID{};
        // 자리를 먼저 넣는다 — 씬 오디오가 이번 프레임의 자리를 넣기 전(틱 안)에 낸 소리도 첫 블록부터 제자리에서 난다.
        pEngine->setEmitter( getEmitterID(), computeAudioPosition( getWorldPosition() ), float3{} );
        return pEngine->postEvent( eventName, getEmitterID() );
    }

    void AudioEmitterComponent::stopAll( Duration fadeSeconds )
    {
        AudioEngine* pEngine = findAudioEngine();
        if ( pEngine != nullptr )
            pEngine->stopEmitter( getEmitterID(), fadeSeconds );
    }

    void AudioEmitterComponent::setParameter( const hashed_string& name, float32 value )
    {
        AudioEngine* pEngine = findAudioEngine();
        if ( pEngine != nullptr )
            pEngine->setEmitterParameter( getEmitterID(), name, value );
    }

    float3 AudioEmitterComponent::computeAudioPosition( const float3& /*listenerPosition*/ ) const
    {
        return getWorldPosition();
    }
} // namespace sw
