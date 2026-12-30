#include "pch.h"

#include "Engine/System/Config/EngineDefaultSettings.h"

#include "Core/File/ProcessRoots.h"
#include "Core/Registry/RegistrationChain.h"

#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw
{
    SW_DEFINE_REGISTRY( EngineDefaultSettingsAutoRegister::getChain, RegistrationChain<const EngineDefaultSettingsAutoRegister> )

    EngineDefaultSettingsAutoRegister::EngineDefaultSettingsAutoRegister( Target& target, LoadFunction pLoad, NeededFunction pIsNeeded ) noexcept
        : _target{ target }
        , _pLoad{ pLoad }
        , _pIsNeeded{ pIsNeeded }
        , _pNext{ getChain().pushFront( this ) }
    {
    }

    const DataPath& EngineDefaultSettingsAutoRegister::resolvePath( const EngineDefaultAssets& defaultAssets, DataPath EngineDefaultAssets::* pPath )
    {
        return defaultAssets.*pPath;
    }

    const AbsolutePath& EngineDefaultSettingsAutoRegister::getProjectRoot()
    {
        return ProcessRoots::get()._project;
    }

    bool EngineDefaultSettingsAutoRegister::isSourceTree()
    {
        return ProcessRoots::get()._bSourceTree != 0;
    }

    const void* EngineDefaultSettingsAutoRegister::requireLoaded( const Target& target, const utf8* pReader )
    {
        const void* const pLoaded = target.get();
        if ( pLoaded == nullptr )
            FatalFormat::reportFatalError( "Engine settings are read before EngineDefaultAssets loaded them, or in a process that does not load them (%#)", pReader );
        return pLoaded;
    }
} // namespace sw
