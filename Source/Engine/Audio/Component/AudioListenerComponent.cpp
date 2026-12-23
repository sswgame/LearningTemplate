#include "pch.h"

#include "Engine/Audio/Component/AudioListenerComponent.h"

#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    AudioListenerComponent::AudioListenerComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _lastState{}
        , _seenTransformVersion{ 0 }
        , _bHasLastState{ SW_FALSE }
        , _sceneAudioSubscription{}
    {
    }

    void AudioListenerComponent::onRegister( GameObjectManager& manager )
    {
        SceneComponent::onRegister( manager );
        _sceneAudioSubscription = manager.getSubsystem<sw::SceneAudioSubsystem>().registerListenerComponent( this );
    }

    void AudioListenerComponent::onUnregister( GameObjectManager& manager )
    {
        _sceneAudioSubscription.reset();
        SceneComponent::onUnregister( manager );
    }

    AudioListenerState AudioListenerComponent::makeListenerState( bool bPoseUnchanged ) const
    {
        AudioListenerState state = _lastState;
        if ( bPoseUnchanged == false )
            state.setPose( getWorldMatrix() );
        state._velocity        = float3{};
        state._mode            = _mode;
        state._screenHalfWidth = _screenHalfWidth;
        state._bActive         = SW_TRUE;
        return state;
    }

    void AudioListenerComponent::onWorldOriginShifted( const float3& delta )
    {
        _lastState._position += delta;
    }

    void AudioListenerComponent::setMode( AudioSpatialMode mode, float32 screenHalfWidth )
    {
        _mode            = mode;
        _screenHalfWidth = screenHalfWidth;
    }
} // namespace sw
