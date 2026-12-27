#include "pch.h"

#include "Engine/Animation/Scene/IAnimationFrameHook.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AnimationFrameHookRegistration::getEntries, const AnimationFrameHookRegistration, "AnimationFrameHookRegistry", RegistrationOrder::ByOrderThenName )

    void AnimationFrameHookRegistry::createAll( vector<unique_ptr<IAnimationFrameHook>>& outHooks )
    {
        const RegistrationList<const AnimationFrameHookRegistration>& registrations = AnimationFrameHookRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            outHooks.push_back( registrations.getAt( index )->_pCreate() );
        }
    }
} // namespace sw
