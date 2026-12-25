#include "pch.h"

#include "Engine/Data/Asset/AssetIdentityProjectRules.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

namespace sw
{
    namespace
    {
        struct AssetIdentityProjectRulesInternal
        {
            /** @brief 기동이 부르는 읽기입니다(`EngineStartupSettings`). 못 읽으면 nullptr 이고 까닭은 `load` 가 남긴다. */
            static shared_ptr<const AssetIdentityRules> loadAtStartup()
            {
                shared_ptr<AssetIdentityRules> pLoaded = make_shared<AssetIdentityRules>();
                if ( AssetIdentityProjectRules::load( EngineDefaultSettingsAutoRegister::getProjectRoot(), *pLoaded ) == false )
                    return nullptr;
                return pLoaded;
            }
        };
    } // namespace

    bool AssetIdentityProjectRules::load( const AbsolutePath& projectRoot, AssetIdentityRules& outRules )
    {
        const AbsolutePath path = projectRoot.join( AssetIdentityRules::kConfigFile );
        AssetIdentityRules loaded;
        const ReadResult   read = ConfigSubsystem::readConfigFile( loaded, path );
        if ( read == ReadResult::Missing )
            SW_LOG_ERROR_ID( "AssetIdentityRules.ConfigMissing", "Asset identity rules %# are missing", path.str() );
        if ( read != ReadResult::Read )
            return false; // 틀린 칸은 읽기 · 검사가 이름과 함께 남겼다
        outRules = std::move( loaded );
        return true;
    }

    const AssetIdentityRules& AssetIdentityProjectRules::get()
    {
        return EngineStartupSettings<AssetIdentityRules, &AssetIdentityProjectRulesInternal::loadAtStartup, &EngineDefaultSettingsAutoRegister::isSourceTree>::get();
    }
} // namespace sw
