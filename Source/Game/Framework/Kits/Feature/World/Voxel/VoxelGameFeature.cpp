#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/Catalog/VoxelBlockCatalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

namespace sw
{
    SW_GAME_FEATURE( Voxel, &activateCatalogFeature<VoxelBlockCatalog> );
} // namespace sw
