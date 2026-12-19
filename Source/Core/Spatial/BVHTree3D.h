#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"

namespace sw
{
    /**
     * @brief 3D BVH 트리의 내부 · 잎 노드입니다.
     */
    struct BVHNode3D
    {
        AABB       _bounds{};
        SlotHandle _handle{};
        int32      _parent{ constant::invalid_index::kInt32 };
        int32      _leftChild{ constant::invalid_index::kInt32 };
        int32      _rightChild{ constant::invalid_index::kInt32 };
        int32      _height{ 0 };

        bool isLeaf() const { return _leftChild == constant::invalid_index::kInt32; }
    };

    /** @brief `BVHTree3D::build` 에 넘기는 잎 하나(핸들과 경계)입니다. */
    struct BVHBuildItem
    {
        SlotHandle _handle{};
        AABB       _bounds{};
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 3D 씬의 공간 질의를 빠르게 하는 동적 BVH(Bounding Volume Hierarchy) 트리입니다.
     */
    class SW_API BVHTree3D
    {
    public:
        BVHTree3D();

        /** @brief @p handle 의 잎을 넣습니다(있으면 옮깁니다). 무효 핸들은 부르는 쪽의 잘못이다. */
        void insert( SlotHandle handle, const AABB& bounds );
        void remove( SlotHandle handle );
        void clear();
        /**
         * @brief 기존 잎을 모두 버리고 @p listItem 의 잎으로 트리를 한 번에 짓습니다(가장 긴 축의 중간값 분할, 높이 차 1 이하).
         * @details 잎마다 `insert`(표면적 휴리스틱 + 회전)하는 것보다 한 자릿수 빠르다. 물리 엔진의 정적 BVH(PhysX · Unity Physics)가 쓰는 일괄 구성이다.
         *          핸들이 겹치면 안 된다(부르는 쪽이 보장한다). 항목 순서는 바뀐다.
         */
        void build( vector<BVHBuildItem> listItem );

        /**
         * @brief 상자에 겹치는 핸들을 찾습니다.
         * @param outListHandle 결과입니다. 부르기 전 내용은 지워집니다.
         */
        void queryAABB( const AABB& queryBox, vector<SlotHandle>& outListHandle ) const;
        /**
         * @brief 광선에 걸리는 핸들을 찾습니다. `outListHandle` 의 기존 내용은 지워집니다.
         * @param direction 방향입니다. 단위 길이가 아니어도 됩니다. 안에서 맞춥니다.
         * @param maxDist 월드 단위 사거리입니다(방향 벡터의 배수가 아닙니다).
         */
        void queryRay( const float3& origin, const float3& direction, float32 maxDist, vector<SlotHandle>& outListHandle ) const;
        /** @brief 구에 겹치는 핸들을 찾습니다. `outListHandle` 의 기존 내용은 지워집니다. */
        void querySphere( const float3& center, float32 radius, vector<SlotHandle>& outListHandle ) const;
        /** @brief 절두체 안의 핸들을 찾습니다. `outListHandle` 의 기존 내용은 지워집니다. */
        void queryFrustum( const float4x4& viewProj, vector<SlotHandle>& outListHandle ) const;

        size_t getHandleCount() const;
        size_t getNodeCount() const;
        int32  getTreeHeight() const;

    private:
        int32 allocateNode();
        void  freeNode( int32 nodeIndex );
        void  insertLeaf( int32 leafIndex );
        void  removeLeaf( int32 leafIndex );
        int32 balance( int32 nodeIndex );
        /** @brief `build` 의 재귀 본체입니다. [first, last) 항목의 부분 트리를 짓고 뿌리 번호를 돌려줍니다. */
        int32 buildRange( vector<BVHBuildItem>& inoutListItem, size_t first, size_t last );
        /** @brief 새 잎의 형제로 가장 좋은 노드(표면적 휴리스틱)를 찾습니다. 트리가 비어 있으면 안 됩니다. */
        int32 findBestSibling( const AABB& leafAABB ) const;
        /** @brief 노드 @p childIndex 로 내려갈 때 잎이 더하는 비용(표면적 증가분 + 상속 비용)입니다. */
        float32 computeDescentCost( int32 childIndex, const AABB& leafAABB, float32 inheritanceCost ) const;
        /** @brief @p startIndex 부터 뿌리까지 올라가며 균형을 잡고 경계와 높이를 다시 맞춥니다. */
        void refitUpward( int32 startIndex );
        /** @brief 노드 @p nodeIndex 의 자식 @p upIndex 를 위로 회전합니다(@p stayIndex 는 남는 다른 자식, @p bUpIsRight 는 올린 쪽이 오른쪽 자식인지). */
        void rotateUp( int32 nodeIndex, int32 upIndex, int32 stayIndex, bool bUpIsRight );
        /** @brief `build` 가 미룬 핸들 → 잎 표를 잎을 훑어 채웁니다(`insert` · `remove` 앞). 미룬 것이 없으면 아무것도 하지 않습니다. */
        void ensureHandleMap();

        static AABB    combineAABB( const AABB& a, const AABB& b );
        static float32 getSurfaceArea( const AABB& box );

    private:
        vector<BVHNode3D>                    _listNode;
        IDAllocator<uint32, IDPolicy::Reuse> _freeNode;
        unordered_map<SlotHandle, int32>     _mapHandleToNode;
        int32                                _rootIndex;
        uint8                                _bHandleMapPending : 1; ///< `build` 뒤 핸들 표를 아직 채우지 않았다 — 질의만 하는 정적 트리(피팅 표면)는 끝까지 채우지 않는다
    };
} // namespace sw
