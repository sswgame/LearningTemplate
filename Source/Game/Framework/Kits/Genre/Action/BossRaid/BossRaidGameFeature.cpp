#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( BossRaid, &ScopedGameFeature::activateCatalogFeature<BossRaidCatalog> );
} // namespace sw
