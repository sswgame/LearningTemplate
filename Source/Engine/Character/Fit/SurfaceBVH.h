/**
 * @file SurfaceBVH.h
 * @brief 삼각형 표면 여럿을 한 BVH(`BVHTree3D`)에 담아, 광선과 가장 가까운 점을 질의하는 구조입니다. 피팅이 겹마다 한 번 만들고 연산들이 나눠 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Spatial/BVHTree3D.h"

#include "Engine/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    /**
     * @brief 삼각형 표면 BVH 입니다. 표면(부품)마다 위치와 인덱스를 복사해서 가지고, 삼각형 하나가 잎 하나입니다.
     * @details 스크래치를 받지 않는 질의는 후보 목록을 멤버 스크래치에 받으므로 한 스레드만 묻습니다. 여러 스레드가 함께 묻는 자리(메시 모디파이어 Conform)는
     *          스레드마다 후보 버퍼를 넘기는 오버로드를 씁니다. 위치가 바뀌면(`setSurfacePositions`) `build` 를 다시 부릅니다.
     */
    class SW_API SurfaceBVH
    {
    public:
        SurfaceBVH();

        /** @brief 표면을 모두 비웁니다. */
        void clear();
        /** @brief 표면 하나를 더하고 그 번호를 돌려줍니다. 삼각형은 @p part 번호를 달고 나옵니다. `build` 전에는 질의에 보이지 않습니다. */
        uint32 addSurface( uint16 part, vector_reference<const float3> listPosition, vector_reference<const uint32> listIndex );
        /** @brief 표면의 위치를 바꿉니다(정점 수가 같아야 합니다). 질의에 보이려면 `build` 를 다시 부릅니다. */
        void setSurfacePositions( uint32 surfaceIndex, vector_reference<const float3> listPosition );
        /** @brief 현재 표면들로 BVH 를 다시 만듭니다. */
        void build();
        /**
         * @brief 삼각형 목록(정점 3 개씩) 하나를 부품 0 표면 하나로 두고 BVH 를 만듭니다. 지난번 목록과 한 바이트도 다르지 않으면 그대로 두고 false 입니다.
         * @details 해시가 아니라 값 비교라 충돌로 낡은 BVH 를 쓰는 일이 없다. 적용마다 같은 대상 메시를 넘기는 자리(메시 모디파이어 Conform)가 다시 짓지 않게 한다.
         */
        bool rebuildFromTriangles( vector_reference<const float3> listTriangle );

        /** @brief 가장 가까운 교차를 찾습니다. @p partFilter 가 `kNoPart` 가 아니면 그 표면만 봅니다. */
        [[nodiscard]] bool findNearestHit( const float3& origin, const float3& direction, float32 maxDistance, GeometryRayHit& outHit,
                                           uint16 partFilter = CharacterGeometryConstant::kNoPart ) const;
        /** @brief `findNearestHit` 와 같되 후보를 @p inoutListScratch 에 받습니다. 상태를 바꾸지 않아 스크래치만 다르면 여러 스레드가 함께 묻습니다. 없으면 비었습니다. */
        [[nodiscard]] optional<GeometryRayHit> findNearestHit( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch,
                                                               uint16 partFilter = CharacterGeometryConstant::kNoPart ) const;
        /** @brief 모든 교차를 거리 순으로 채웁니다(비우고 채움). 후보는 @p inoutListScratch 에 받아 스크래치만 다르면 여러 스레드가 함께 묻습니다. */
        void collectHits( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch, vector<GeometryRayHit>& outListHit,
                          uint16 partFilter = CharacterGeometryConstant::kNoPart ) const;
        /** @brief @p maxDistance 안에서 가장 가까운 표면 점을 찾습니다. */
        [[nodiscard]] bool findClosestPoint( const float3& point, float32 maxDistance, GeometryClosestPoint& outClosest,
                                             uint16 partFilter = CharacterGeometryConstant::kNoPart ) const;
        /** @brief `findClosestPoint` 와 같되 후보를 @p inoutListScratch 에 받습니다(여러 스레드 질의용). 없으면 비었습니다. */
        [[nodiscard]] optional<GeometryClosestPoint> findClosestPoint( const float3& point, float32 maxDistance, vector<SlotHandle>& inoutListScratch,
                                                                       uint16 partFilter = CharacterGeometryConstant::kNoPart ) const;

        /** @brief 만든 삼각형 수를 반환합니다. */
        uint32 getTriangleCount() const { return static_cast<uint32>( _listTriangleSurface.size() ); }
        /** @brief 표면 수입니다. */
        uint32 getSurfaceCount() const { return static_cast<uint32>( _listSurface.size() ); }

    private:
        struct Surface
        {
            vector<float3> _listPosition{};
            vector<uint32> _listIndex{};
            uint16         _part{ 0 };
        };

        void getTriangle( uint32 globalTriangle, float3& outA, float3& outB, float3& outC ) const;

    private:
        BVHTree3D                  _tree;
        vector<Surface>            _listSurface;
        vector<uint32>             _listTriangleSurface; /**< 전역 삼각형에서 표면 번호로 가는 매핑이다. */
        vector<uint32>             _listTriangleLocal;   /**< 전역 삼각형에서 표면 안 삼각형 번호로 가는 매핑이다. */
        mutable vector<SlotHandle> _listScratchHandle;   /**< 질의 후보를 담는 스크래치 버퍼다. */
    };
} // namespace sw
