#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( ExtractionRaid, &ScopedGameFeature::activateCatalogFeature<ExtractionRaidCatalog> );
} // namespace sw
