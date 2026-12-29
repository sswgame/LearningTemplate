/**
 * @file BVHTree3DTestAccess.h
 * @brief 테스트가 `BVHTree3D` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Spatial/BVHTree3D.h"

#if defined( SW_SHIPPING )
    #error "BVHTree3DTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct BVHTree3DTestAccess @brief `BVHTree3D` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BVHTree3DTestAccess
    {
        static void queryAABB( const BVHTree3D& self, const AABB& queryBox, vector<SlotHandle>& outListHandle ) { self.queryAABB( queryBox, outListHandle ); }

        static size_t getHandleCount( const BVHTree3D& self )
        {
            // 미룬 동안은 `build` 가 지은 그대로다 — 잎 N 개에 노드 2N - 1 개.
            return self._bHandleMapPending == SW_TRUE ? ( self._listNode.size() + 1 ) / 2 : self._mapHandleToNode.size();
        }

        static int32 getTreeHeight( const BVHTree3D& self )
        {
            if ( self._rootIndex == constant::invalid_index::kInt32 )
                return 0;
            return self._listNode[static_cast<size_t>( self._rootIndex )]._height;
        }
        static void remove( BVHTree3D& self, SlotHandle handle ) { self.remove( handle ); }
    };
} // namespace sw
