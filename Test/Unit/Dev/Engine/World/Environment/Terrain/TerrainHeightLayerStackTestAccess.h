/**
 * @file TerrainHeightLayerStackTestAccess.h
 * @brief 테스트가 `TerrainHeightLayerStack` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Dev/Engine/World/Environment/Terrain/TerrainHeightLayerStack.h"

#if defined( SW_SHIPPING )
    #error "TerrainHeightLayerStackTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TerrainHeightLayerStackTestAccess @brief `TerrainHeightLayerStack` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TerrainHeightLayerStackTestAccess
    {
        static const vector<TerrainHeightLayer>& getLayers( const TerrainHeightLayerStack& self ) { return self._listLayer; }

        static const TerrainHeightLayerStack* find( const TerrainComponent& terrain )
        {
            return TerrainHeightLayerStack::findMutable( terrain );
        }
        static bool removeLayer( TerrainComponent& terrain, const void* pSource ) { return TerrainHeightLayerStack::removeLayer( terrain, pSource ); }
    };
} // namespace sw
