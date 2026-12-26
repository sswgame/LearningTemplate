#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( TacticsSRPG, &GameFeatureScope::activateCatalogFeature<SRPGCatalog> );
} // namespace sw
