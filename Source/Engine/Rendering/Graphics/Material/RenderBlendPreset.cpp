#include "pch.h"

#include "Engine/Rendering/Graphics/Material/RenderBlendPreset.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Compose/ReflectedXMLFile.h"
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
        const RenderBlendPresetTable& table = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getSettings<EngineDefaultSettings<RenderBlendPresetTable, &EngineDefaultAssets::_blendPresets>>();
        for ( const RenderBlendPreset& preset : table._listPreset )
        {
            if ( preset._name == name )
                return &preset;
        }
        return nullptr;
    }
} // namespace sw
