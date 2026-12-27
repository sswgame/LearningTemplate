#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{
    SW_GAME_FEATURE( MechArena, &ScopedGameFeature::activateCatalogFeature<MechCatalog> );
} // namespace sw
