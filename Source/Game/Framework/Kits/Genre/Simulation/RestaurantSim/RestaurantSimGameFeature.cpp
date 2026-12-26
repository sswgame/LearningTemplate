#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/RestaurantSim/RestaurantCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"

namespace sw
{
    SW_GAME_FEATURE( RestaurantSim, &GameFeatureScope::activateCatalogFeature<RestaurantCatalog, RecipeCatalog> );
} // namespace sw
