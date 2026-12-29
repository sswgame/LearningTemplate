/**
 * @file SpatialHashGrid2DTestAccess.h
 * @brief 테스트가 `SpatialHashGrid2D` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Spatial/SpatialHashGrid2D.h"

#if defined( SW_SHIPPING )
    #error "SpatialHashGrid2DTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct SpatialHashGrid2DTestAccess @brief `SpatialHashGrid2D` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SpatialHashGrid2DTestAccess
    {
        static void    queryAABB( const SpatialHashGrid2D& self, float32 minX, float32 minY, float32 maxX, float32 maxY, vector<SlotHandle>& outListHandle ) { self.queryAABB( minX, minY, maxX, maxY, outListHandle ); }
        static void    queryRay( const SpatialHashGrid2D& self, float32 startX, float32 startY, float32 dirX, float32 dirY, float32 maxDist, vector<SlotHandle>& outListHandle ) { self.queryRay( startX, startY, dirX, dirY, maxDist, outListHandle ); }
        static float32 getCellSize( const SpatialHashGrid2D& self ) { return self._cellSize; }
        static size_t  getHandleCount( const SpatialHashGrid2D& self ) { return self._mapHandleBound.size(); }
        static void    insert( SpatialHashGrid2D& self, SlotHandle handle, float32 minX, float32 minY, float32 maxX, float32 maxY ) { self.insert( handle, minX, minY, maxX, maxY ); }
    };
} // namespace sw
