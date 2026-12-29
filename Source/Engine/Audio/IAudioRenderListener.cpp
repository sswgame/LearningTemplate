#include "pch.h"

#include "Engine/Audio/IAudioRenderListener.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AudioRenderListenerRegistration::getEntries, build::PresentInDev<const AudioRenderListenerRegistration>, "AudioRenderListenerRegistry", RegistrationOrder::ByOrderThenName )

    void AudioRenderListenerRegistry::notifyRenderedBlock( const float32* pSample, uint32 frameCount, AudioChannelLayout layout )
    {
        const RegistrationList<build::PresentInDev<const AudioRenderListenerRegistration>>& registrations = AudioRenderListenerRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            registrations.getAt( index )->_pListener->onRenderedBlock( pSample, frameCount, layout );
        }
    }

    void AudioRenderListenerRegistry::notifyStreamEnded( AudioChannelLayout layout )
    {
        const RegistrationList<build::PresentInDev<const AudioRenderListenerRegistration>>& registrations = AudioRenderListenerRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            registrations.getAt( index )->_pListener->onStreamEnded( layout );
        }
    }
} // namespace sw
