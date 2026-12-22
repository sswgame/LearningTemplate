#include "pch.h"

#include "Dev/Tools/Module/ModuleCatalogLoader.h"

#include "Core/Base/expected.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/System/Module/ModuleCatalog.h"

namespace sw
{
    bool ModuleCatalogLoader::loadAndResolve( uint8 targetMask, ModuleCatalog& outCatalog, ModuleResolution& outResolution )
    {
        // 무엇을 어떤 순서로 올릴지는 빌드가 모듈 표에 적어 두었다. 런타임은 이 호스트 대상에 해당하는 줄을 고른다.
        const expected<void> loaded = outCatalog.loadTable( ModuleCatalog::findTablePath() );
        if ( loaded.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModuleCatalog.ModuleCatalog", "Module catalog: %#", loaded.error() );
            return false;
        }
        outCatalog.select( targetMask, outResolution );
        SW_LOG_INFO_ID( "ModuleCatalog.ModulesActiveOff", "Modules: %# active, %# off", outResolution._listLoadOrder.size(), outResolution._listInactive.size() );
        for ( const ModuleInactiveEntry& inactive : outResolution._listInactive )
        {
            SW_LOG_INFO_ID( "ModuleCatalog.ModuleOff", "Module %# is off — %#", inactive._name.c_str(), inactive._reason.c_str() );
        }
        return true;
    }
} // namespace sw
