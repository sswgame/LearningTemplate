#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( BattleRoyale, &activateCatalogFeature<BattleRoyaleCatalog> );
} // namespace sw
