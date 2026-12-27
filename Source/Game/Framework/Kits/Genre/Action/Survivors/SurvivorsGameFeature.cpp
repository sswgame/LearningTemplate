#include "pch.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

namespace sw
{
    SW_GAME_FEATURE( Survivors, &ScopedGameFeature::activateCatalogFeature<RunUpgradeCatalog> );
} // namespace sw
