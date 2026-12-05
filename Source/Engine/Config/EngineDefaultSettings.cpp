#include "pch.h"

#include "Engine/Config/EngineDefaultSettings.h"

#include "Core/File/ProcessRoots.h"
#include "Core/Registry/RegistrationChain.h"

#include "Engine/Config/EngineDefaultAssets.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_CHAIN( EngineDefaultSettingsRegistrar::getChain, const EngineDefaultSettingsRegistrar )

    EngineDefaultSettingsRegistrar::EngineDefaultSettingsRegistrar( RegistrationSlot<const void>& slot, LoadFunction pLoad, NeededFunction pIsNeeded )
        : _slot{ slot }
        , _pLoad{ pLoad }
        , _pIsNeeded{ pIsNeeded }
        , _pNext{ getChain().pushFront( this ) }
    {
    }

    const DataPath& EngineDefaultSettingsRegistrar::resolvePath( const EngineDefaultAssets& defaultAssets, DataPath EngineDefaultAssets::* pPath )
    {
        return defaultAssets.*pPath;
    }

    const AbsolutePath& EngineDefaultSettingsRegistrar::getProjectRoot()
    {
        return ProcessRoots::get()._project;
    }

    bool EngineDefaultSettingsRegistrar::isSourceTree()
    {
        return ProcessRoots::get()._bSourceTree != 0;
    }
} // namespace sw
