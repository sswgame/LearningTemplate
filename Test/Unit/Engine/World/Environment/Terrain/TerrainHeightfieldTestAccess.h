/**
 * @file TerrainHeightfieldTestAccess.h
 * @brief 테스트가 `TerrainHeightfield` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Environment/Placement/SurfaceLayerWeights.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"

#if defined( SW_SHIPPING )
    #error "TerrainHeightfieldTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TerrainHeightfieldTestAccess @brief `TerrainHeightfield` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TerrainHeightfieldTestAccess
    {
        static void                makeHeightfieldAsset( const TerrainHeightfield& self, float32 heightMin, float32 heightMax, HeightfieldAsset& outData ) { self.makeHeightfieldAsset( self._listHeight, heightMin, heightMax, outData ); }
        static SurfaceLayerWeights computeLayerWeightsAtUV( const TerrainHeightfield& self, float32 terrainU, float32 terrainV ) { return self.computeLayerWeightsAtUV( terrainU, terrainV ); }
    };
} // namespace sw
