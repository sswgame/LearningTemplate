#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Restaurant/RestaurantCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

namespace sw
{
    SW_GAME_FEATURE( Restaurant, &ScopedGameFeature::activateCatalogFeature<RestaurantCatalog, RecipeCatalog> );
} // namespace sw
