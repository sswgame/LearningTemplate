#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Soccer/SoccerCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( Soccer, &ScopedGameFeature::activateCatalogFeature<SportsTeamCatalog, SoccerCatalog> );
} // namespace sw
