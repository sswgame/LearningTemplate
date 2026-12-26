#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureCooking.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

namespace sw
{
    SW_GAME_FEATURE( ActionAdventure, &GameFeatureScope::activateCatalogFeature<AdventureRegionCatalog, QuestCatalog, AdventureCooking, RecipeCatalog> );
} // namespace sw
