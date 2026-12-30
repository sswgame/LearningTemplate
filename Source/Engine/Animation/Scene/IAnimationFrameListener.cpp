#include "pch.h"

#include "Engine/Animation/Scene/IAnimationFrameListener.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( AnimationFrameListenerRegistration::getEntries, RegistrationList<build::PresentInDev<const AnimationFrameListenerRegistration>>, RegistrationOrder::ByOrderThenName )

    void AnimationFrameListenerRegistry::createAll( vector<unique_ptr<IAnimationFrameListener>>& outListListener )
    {
        const RegistrationList<build::PresentInDev<const AnimationFrameListenerRegistration>>& registrations = AnimationFrameListenerRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            outListListener.push_back( registrations.getAt( index )->_pCreate() );
        }
    }
} // namespace sw
