#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardBattle.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( CardGame, &GameFeatureScope::activateCatalogFeature<CardBattleCatalog> );
} // namespace sw
