#include "pch.h"

#include "Engine/Animation/Scene/IAnimationFrameHook.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    SW_DEFINE_REGISTRY( AnimationFrameHookRegistration::getEntries, RegistrationList<build::PresentInDev<const AnimationFrameHookRegistration>>, RegistrationOrder::ByOrderThenName )

    void AnimationFrameHookRegistry::createAll( vector<unique_ptr<IAnimationFrameHook>>& outListHook )
    {
        const RegistrationList<build::PresentInDev<const AnimationFrameHookRegistration>>& registrations = AnimationFrameHookRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            outListHook.push_back( registrations.getAt( index )->_pCreate() );
        }
    }
} // namespace sw
