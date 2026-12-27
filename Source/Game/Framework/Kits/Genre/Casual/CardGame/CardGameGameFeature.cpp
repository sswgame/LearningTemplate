#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardBattle.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( CardGame, &ScopedGameFeature::activateCatalogFeature<CardBattleCatalog> );
} // namespace sw
