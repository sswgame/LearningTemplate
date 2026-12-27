#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( ExtractionRaid, &GameFeatureScope::activateCatalogFeature<ExtractionRaidCatalog> );
} // namespace sw
