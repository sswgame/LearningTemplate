#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( MechArena, &GameFeatureScope::activateCatalogFeature<MechCatalog> );
} // namespace sw
