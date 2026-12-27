#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( SeaVoyage, &ScopedGameFeature::activateCatalogFeature<SeaVoyageCatalog> );
} // namespace sw
