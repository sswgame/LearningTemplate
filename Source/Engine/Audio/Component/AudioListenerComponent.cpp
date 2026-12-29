#include "pch.h"

#include "Engine/Audio/Component/AudioListenerComponent.h"

namespace sw
{
    AudioListenerComponent::AudioListenerComponent( GameObject& owner )
        : SceneComponent{ owner }
        , _lastState{}
        , _seenTransformVersion{ 0 }
        , _bHasLastState{ SW_FALSE }
    {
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
} // namespace sw
