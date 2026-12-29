#include "pch.h"

#include "Engine/System/Config/BakedEngineConfig.h"

#include "Engine/System/Config/Serialization/ConfigText.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"

namespace sw
{
    expected<string> BakedEngineConfig::readSectionText( const utf8* pSection )
    {
        static constexpr const utf8* kLabel = "EngineConfig.json (configure-time copy)";
        string                       engineJSON;
        if ( PlatformConfigOverride::composeBakedEngineConfig( engineJSON ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the platform override could not be applied (the log names it)", kLabel } );
        return ConfigText::extractSection( engineJSON, kLabel, pSection );
    }
} // namespace sw
