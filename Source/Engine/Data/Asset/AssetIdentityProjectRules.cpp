#include "pch.h"

#include "Engine/Data/Asset/AssetIdentityProjectRules.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/System/Config/ConfigSubsystem.h"

namespace sw
{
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
} // namespace sw
