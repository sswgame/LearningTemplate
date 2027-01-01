#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Baseball/BaseballCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( Baseball, &ScopedGameFeature::activateCatalogFeature<SportsTeamCatalog, BaseballCatalog> );
} // namespace sw
