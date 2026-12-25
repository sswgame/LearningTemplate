#include "pch.h"

#include "Engine/Rendering/Graphics/Material/RenderBlendPreset.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

namespace sw
{
    bool RenderBlendPresetTable::loadFromAsset( const AssetID& assetID )
    {
        if ( ReflectedXMLFile::loadDesc( assetID, *this ) )
            return true;
        SW_LOG_ERROR_ID( "RenderBlendPresetTable.LoadFailed", "The blend preset table '%#' could not be loaded", assetID.view() );
        return false;
    }

    const RenderBlendPreset* RenderBlendPresetTable::find( string_view name )
    {
        for ( const RenderBlendPreset& preset : EngineDefaultSettings<RenderBlendPresetTable, &EngineDefaultAssets::_blendPresets>::get()._listPreset )
        {
            if ( preset._name == name )
                return &preset;
        }
        return nullptr;
    }
} // namespace sw
