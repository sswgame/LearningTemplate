#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyRoundSeries.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( PartyArena, &GameFeatureScope::activateCatalogFeature<PartyRoundSeries> );
} // namespace sw
