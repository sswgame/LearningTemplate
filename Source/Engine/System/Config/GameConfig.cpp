#include "pch.h"

#include "Engine/System/Config/GameConfig.h"

#include "Core/File/PathText.h"
#include "Core/Path/PathRules.h"

namespace sw
{
    string GameConfig::getGameName() const
    {
        return string{ PathText::getFileNamePart( PathRules::trimTrailingSlashes( _packRoot.get() ) ) };
    }
} // namespace sw
