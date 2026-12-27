#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorRules.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( AsymmetricHorror, &ScopedGameFeature::activateCatalogFeature<AsymmetricHorrorRulesCatalog> );
} // namespace sw
