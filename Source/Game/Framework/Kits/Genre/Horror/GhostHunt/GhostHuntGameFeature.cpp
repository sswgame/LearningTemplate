#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( GhostHunt, &ScopedGameFeature::activateCatalogFeature<GhostCatalog> );
} // namespace sw
