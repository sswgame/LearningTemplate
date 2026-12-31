/**
 * @file SurfaceBVH.h
 * @brief 삼각형 표면 하나를 BVH(`BVHTree3D`)에 담아, 광선과 가장 가까운 점을 질의하는 구조입니다. 피팅이 부품마다 하나씩 만들고 연산들이 나눠 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/VectorMath.h"
#include "Core/Spatial/BVHTree3D.h"

namespace sw
{
    /**
     * @brief 삼각형 표면 BVH 입니다. 위치와 인덱스를 복사해서 가지고, 삼각형 하나가 잎 하나입니다.
     * @details 질의는 후보 목록을 부르는 쪽의 스크래치(`inoutListScratch`)에 받고 상태를 바꾸지 않아, 스크래치만 다르면 여러 스레드가 함께 묻습니다(피팅 연산 · 메시 모디파이어 Conform).
     */
    class SW_API SurfaceBVH
    {
    public:
        /** @brief 광선이 삼각형에 맞은 지점입니다. */
        struct RayHit
        {
            float3  _normal{};               ///< 맞은 삼각형의 면 법선이다(감은 방향 기준).
            uint32  _triangle{ 0 };          ///< 삼각형 번호다.
            float32 _distance{ 0.0f };       ///< 광선 시작에서의 거리다.
            float32 _baryU{ 0.0f };          ///< 무게중심 좌표다(두 번째 정점 가중치).
            float32 _baryV{ 0.0f };          ///< 무게중심 좌표다(세 번째 정점 가중치).
            uint8   _bFrontFace{ SW_FALSE }; ///< 광선이 면의 앞(법선 쪽)에서 들어왔는지 나타낸다.
        };

        /** @brief 표면 위에서 한 점에 가장 가까운 지점입니다. */
        struct ClosestPoint
        {
            float3  _point{};          ///< 가장 가까운 점이다.
            float3  _normal{};         ///< 그 삼각형의 면 법선이다(단위 벡터).
            uint32  _triangle{ 0 };    ///< 삼각형 번호다.
            float32 _distance{ 0.0f }; ///< 질의 점까지의 거리다.
            float32 _baryU{ 0.0f };    ///< 무게중심 좌표다(두 번째 정점 가중치).
            float32 _baryV{ 0.0f };    ///< 무게중심 좌표다(세 번째 정점 가중치).
        };

        /** @brief 표면을 @p listPosition · @p listIndex 의 삼각형들로 바꾸고 BVH 를 만듭니다(앞 표면은 버린다). */
        void build( vector_reference<const float3> listPosition, vector_reference<const uint32> listIndex );
        /**
         * @brief 삼각형 목록(정점 3 개씩)으로 BVH 를 만듭니다. 지난번 목록과 한 바이트도 다르지 않으면 그대로 두고 false 입니다.
         * @details 해시가 아니라 값 비교라 충돌로 낡은 BVH 를 쓰는 일이 없다. 적용마다 같은 대상 메시를 넘기는 자리(메시 모디파이어 Conform)가 다시 짓지 않게 한다.
         */
        bool rebuildFromTriangles( vector_reference<const float3> listTriangle );

        /** @brief 가장 가까운 교차를 찾습니다. 없으면 비었습니다. */
        [[nodiscard]] optional<RayHit> findNearestHit( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch ) const;
        /** @brief @p maxDistance 안에 교차가 하나라도 있으면 true 입니다(`findNearestHit` 이 찾는 것과 같다). 처음 맞은 삼각형에서 멈춥니다. */
        [[nodiscard]] bool hasHit( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch ) const;
        /** @brief 모든 교차를 거리 순으로 채웁니다(비우고 채움). */
        void collectHits( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch, vector<RayHit>& outListHit ) const;
        /** @brief @p maxDistance 안에서 가장 가까운 표면 점을 찾습니다. 없으면 비었습니다. */
        [[nodiscard]] optional<ClosestPoint> findClosestPoint( const float3& point, float32 maxDistance, vector<SlotHandle>& inoutListScratch ) const;

    private:
        void getTriangle( uint32 triangle, float3& outA, float3& outB, float3& outC ) const;

    private:
        BVHTree3D      _tree{};
        vector<float3> _listPosition{};
        vector<uint32> _listIndex{};
    };
} // namespace sw
