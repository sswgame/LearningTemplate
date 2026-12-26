#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( SideScrollConquest, &GameFeatureScope::activateCatalogFeature<ConquestCatalog> );
} // namespace sw
