#include "pch.h"

#include "Engine/Animation/Scene/IAnimationFrameObserver.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AnimationFrameObserverRegistration::getEntries, const AnimationFrameObserverRegistration, "AnimationFrameObserverRegistry", RegistrationOrder::ByOrderThenName, true )

    void AnimationFrameObserverRegistry::createAll( vector<unique_ptr<IAnimationFrameObserver>>& outListObserver )
    {
        const RegistrationList<const AnimationFrameObserverRegistration>& registrations = AnimationFrameObserverRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            outListObserver.push_back( registrations.getAt( index )->_pCreate() );
        }
    }
} // namespace sw
