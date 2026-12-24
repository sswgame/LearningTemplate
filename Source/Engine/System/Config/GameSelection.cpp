#include "pch.h"

#include "Engine/System/Config/GameSelection.h"

#include "Core/File/PathText.h"
#include "Core/String/StringBuilder.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    string GameSelection::getName()
    {
        return string{ config::kGameName };
    }

    string GameSelection::getConfigPath()
    {
        return makePresetPath( config::kDirRuntimeGamePreset );
    }

    string GameSelection::getServerConfigPath()
    {
        return makePresetPath( config::kDirRuntimeServerPreset );
    }

    string GameSelection::makePresetPath( string_view folder )
    {
        StringBuilder<constant::buffer::kMax128> fileName;
        fileName.appendFormat( "%#.json", getName() );
        return PathText::joinPath( folder, fileName.view() );
    }
} // namespace sw
