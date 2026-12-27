#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( CoopScavenger, &ScopedGameFeature::activateCatalogFeature<ScavengerCatalog> );
} // namespace sw
