#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorRules.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( AsymmetricHorror, &GameFeatureScope::activateCatalogFeature<AsymmetricHorrorRulesCatalog> );
} // namespace sw
