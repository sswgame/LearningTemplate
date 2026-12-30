#include "pch.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"

namespace sw
{
    SW_DEFINE_REGISTRY( ModuleSubsystemAutoRegister::getChain, RegistrationChain<ModuleSubsystemAutoRegister> )

    ModuleSubsystemAutoRegister::ModuleSubsystemAutoRegister( ModuleSubsystemScope targetScope, SubsystemHostMask host ) noexcept
        : _pNext{ getChain().pushFront( this ) }
        , _targetScope{ targetScope }
        , _host{ host }
    {
    }
} // namespace sw
