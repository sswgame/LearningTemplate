#include "pch.h"

#include "Engine/System/Module/ModuleLoaderSubsystem.h"

#include "Core/Memory/Memory.h"

namespace sw
{
    ModuleLoaderSubsystem::ModuleLoaderSubsystem( ModuleTypeLoaderDelegate moduleTypeLoader )
        : _moduleTypeLoader{ std::move( moduleTypeLoader ) }
        , _scenesReleasedDelegate{}
        , _resolution{}
    {
    }

    void ModuleLoaderSubsystem::registerScenesReleasedDelegate( Delegate<void()> callback )
    {
        SW_ASSERT( _scenesReleasedDelegate.isBound() == false );
        _scenesReleasedDelegate = std::move( callback );
    }

    bool ModuleLoaderSubsystem::loadTypeProviders()
    {
        return _moduleTypeLoader.isBound() == false || _moduleTypeLoader();
    }

    void ModuleLoaderSubsystem::onScenesReleased()
    {
        if ( _scenesReleasedDelegate.isBound() )
            _scenesReleasedDelegate();
    }
} // namespace sw
