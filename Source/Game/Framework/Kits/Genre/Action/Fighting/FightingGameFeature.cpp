#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( Fighting, &GameFeatureScope::activateCatalogFeature<FighterCatalog> );
} // namespace sw
