#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"

namespace sw
{
    SW_GAME_FEATURE( MonsterHuntRPG, &GameFeatureScope::activateCatalogFeature<MonsterHuntCatalog, RecipeCatalog> );
} // namespace sw
