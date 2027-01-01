#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/SceneEntryDef.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"

namespace sw
{
    bool SceneEntryDef::validateMap( string_view sourceName ) const
    {
        if ( _map.isSet() && AssetIO::hasAsset( AssetID{ _map.get() } ) )
            return true;
        SW_LOG_ERROR_ID( "SceneEntryDef.MapMissing", "%#: map '%#' does not exist", sourceName, _map.isSet() ? _map.c_str() : "" );
        return false;
    }
} // namespace sw
