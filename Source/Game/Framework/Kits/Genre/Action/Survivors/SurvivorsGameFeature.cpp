#include "pch.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

namespace sw
{
    SW_GAME_FEATURE( Survivors, &GameFeatureScope::activateCatalogFeature<RunUpgradeCatalog> );
} // namespace sw
