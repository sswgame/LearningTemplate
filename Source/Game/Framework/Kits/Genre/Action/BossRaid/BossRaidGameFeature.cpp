#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( BossRaid, &GameFeatureScope::activateCatalogFeature<BossRaidCatalog> );
} // namespace sw
