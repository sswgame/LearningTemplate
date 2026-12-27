#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( RuinTrial, &ScopedGameFeature::activateCatalogFeature<RuinTrialCatalog> );
} // namespace sw
