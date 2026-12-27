#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"

namespace sw
{
    SW_GAME_FEATURE( MonsterHuntRPG, &ScopedGameFeature::activateCatalogFeature<MonsterHuntCatalog, RecipeCatalog> );
} // namespace sw
