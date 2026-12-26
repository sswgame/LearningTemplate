#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( GhostHunt, &GameFeatureScope::activateCatalogFeature<GhostCatalog> );
} // namespace sw
