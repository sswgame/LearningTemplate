#include "pch.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_CHAIN( ModuleSubsystemAutoRegister::getChain, ModuleSubsystemAutoRegister )

    ModuleSubsystemAutoRegister::ModuleSubsystemAutoRegister( ModuleSubsystemScope targetScope ) noexcept
        : _pNext{ getChain().pushFront( this ) }
        , _targetScope{ targetScope }
    {
    }
} // namespace sw
