#include "pch.h"

#include "Dev/Tools/Module/HotReload/BuiltModuleImageSource.h"

#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Module/HotReload/ModuleShadowCopy.h"
#include "Dev/Tools/Module/ModuleLibrary.h"

namespace sw
{
    AbsolutePath BuiltModuleImageSource::getModuleFolder() const
    {
        return DynamicLibrary::getModuleFolder();
    }

    AbsolutePath BuiltModuleImageSource::findModulePath( string_view moduleName ) const
    {
        return DynamicLibrary::findModuleLibraryPath( moduleName );
    }

    bool BuiltModuleImageSource::writeShadowCopy( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, AbsolutePath& outShadowPath )
    {
        return ModuleShadowCopy::writeShadowCopy( params, inoutSerials, inoutLibraryName, outShadowPath );
    }

    ModuleLibrary BuiltModuleImageSource::openLibrary( string_view moduleName, const AbsolutePath& libraryPath )
    {
        return ModuleLibrary::open( moduleName, libraryPath );
    }
} // namespace sw
