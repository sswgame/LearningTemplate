#include "pch.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_CHAIN( ModuleSubsystemRegistrar::getChain, ModuleSubsystemRegistrar )

    ModuleSubsystemRegistrar::ModuleSubsystemRegistrar( ModuleSubsystemScope targetScope ) noexcept
        : _pNext{ getChain().pushFront( this ) }
        , _targetScope{ targetScope }
    {
    }
} // namespace sw
