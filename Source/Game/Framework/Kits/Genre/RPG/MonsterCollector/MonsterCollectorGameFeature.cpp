#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterCollectorCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( MonsterCollector, &ScopedGameFeature::activateCatalogFeature<MonsterCollectorCatalog> );
} // namespace sw
