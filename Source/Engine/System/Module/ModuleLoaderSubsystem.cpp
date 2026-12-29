#include "pch.h"

#include "Engine/System/Module/ModuleLoaderSubsystem.h"

#include "Core/Memory/Memory.h"

namespace sw
{
    ModuleLoaderSubsystem::ModuleLoaderSubsystem( ModuleTypeLoaderDelegate moduleTypeLoader )
        : _moduleTypeLoader{ std::move( moduleTypeLoader ) }
        , _scenesReleasedHook{}
        , _resolution{}
    {
    }

    void ModuleLoaderSubsystem::registerScenesReleasedHook( Delegate<void()> hook )
    {
        SW_ASSERT( _scenesReleasedHook.isBound() == false );
        _scenesReleasedHook = std::move( hook );
    }

    bool ModuleLoaderSubsystem::loadTypeProviders()
    {
        return _moduleTypeLoader.isBound() == false || _moduleTypeLoader();
    }

    void ModuleLoaderSubsystem::onScenesReleased()
    {
        if ( _scenesReleasedHook.isBound() )
            _scenesReleasedHook();
    }
} // namespace sw
