#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( SideScrollConquest, &ScopedGameFeature::activateCatalogFeature<ConquestCatalog> );
} // namespace sw
