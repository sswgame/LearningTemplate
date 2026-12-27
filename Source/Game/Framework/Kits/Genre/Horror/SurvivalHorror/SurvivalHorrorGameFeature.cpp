#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( SurvivalHorror, &ScopedGameFeature::activateCatalogFeature<SurvivalHorrorCatalog> );
} // namespace sw
