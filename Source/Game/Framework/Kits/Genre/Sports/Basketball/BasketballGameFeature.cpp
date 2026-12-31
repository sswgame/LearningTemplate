#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Basketball/BasketballCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( Basketball, &ScopedGameFeature::activateCatalogFeature<SportsTeamCatalog, BasketballCatalog> );
} // namespace sw
