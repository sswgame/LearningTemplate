#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( BattleRoyale, &ScopedGameFeature::activateCatalogFeature<BattleRoyaleCatalog> );
} // namespace sw
