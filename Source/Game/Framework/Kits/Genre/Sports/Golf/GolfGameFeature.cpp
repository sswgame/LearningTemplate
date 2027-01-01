#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCatalog.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/SportsTeamCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( Golf, &ScopedGameFeature::activateCatalogFeature<SportsTeamCatalog, GolfCatalog> );
} // namespace sw
