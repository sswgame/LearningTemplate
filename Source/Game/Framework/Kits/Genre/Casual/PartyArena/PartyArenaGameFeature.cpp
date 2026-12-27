#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyRoundSeries.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( PartyArena, &ScopedGameFeature::activateCatalogFeature<PartyRoundSeries> );
} // namespace sw
