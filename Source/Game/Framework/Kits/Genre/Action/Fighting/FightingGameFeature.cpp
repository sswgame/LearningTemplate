#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( Fighting, &ScopedGameFeature::activateCatalogFeature<FighterCatalog> );
} // namespace sw
