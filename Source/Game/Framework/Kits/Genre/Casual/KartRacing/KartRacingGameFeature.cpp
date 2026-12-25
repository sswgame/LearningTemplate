#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartTrack.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( KartRacing, &GameFeatureScope::activateCatalogFeature<KartTrackCatalog> );
} // namespace sw
