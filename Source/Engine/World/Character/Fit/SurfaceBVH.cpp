#include "pch.h"

#include "Engine/World/Character/Fit/SurfaceBVH.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    namespace
    {
        /** @brief 평평한 삼각형도 부피가 있게 상자를 조금 키운다(광선 슬랩 판정의 0 두께 모서리). */
        constexpr float32 kBoundsPadding = 1.0e-4f;

        /** @brief 최근접 점을 찾는 반지름의 단계(최대 거리의 비율)입니다. 가까운 표면이 있는 점은 첫 단계에서 끝난다. 2 의 거듭제곱이라 마지막 단계가 최대 거리 그대로다. */
        constexpr float32 kArrSearchRadiusScale[] = { 0.0625f, 0.25f, 1.0f };

        struct HitDistanceLess
        {
            bool operator()( const SurfaceBVH::RayHit& lhs, const SurfaceBVH::RayHit& rhs ) const { return lhs._distance < rhs._distance; }
        };

        /** @brief 삼각형 @p a @p b @p c 와의 광선 맞음 @p triangleHit 을 삼각형 @p triangle 의 결과로 옮깁니다. */
        SurfaceBVH::RayHit makeSurfaceRayHit( const Ray::TriangleHit& triangleHit, const float3& a, const float3& b, const float3& c, uint32 triangle )
        {
            SurfaceBVH::RayHit hit;
            hit._distance   = triangleHit._distance;
            hit._baryU      = triangleHit._baryU;
            hit._baryV      = triangleHit._baryV;
            hit._triangle   = triangle;
            hit._normal     = CharacterGeometryUtil::makeUnitOr( ( b - a ).cross( c - a ), float3::UnitY );
            hit._bFrontFace = triangleHit._bFrontFace;
            return hit;
        }
    } // namespace

    void SurfaceBVH::build( vector_reference<const float3> listPosition, vector_reference<const uint32> listIndex )
    {
        _listPosition.assign( listPosition.begin(), listPosition.end() );
        _listIndex.assign( listIndex.begin(), listIndex.end() );
        const uint32                 triangleCount = static_cast<uint32>( _listIndex.size() / 3 );
        vector<BVHTree3D::BuildItem> listItem;
        listItem.reserve( triangleCount );
        const float3 padding( kBoundsPadding );
        for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
        {
            float3 a;
            float3 b;
            float3 c;
            getTriangle( triangle, a, b, c );
            AABB bounds;
            bounds._min = float3::min( float3::min( a, b ), c ) - padding;
            bounds._max = float3::max( float3::max( a, b ), c ) + padding;
            listItem.push_back( BVHTree3D::BuildItem{ SlotHandle::make( triangle, 1 ), bounds } );
        }
        _tree.build( std::move( listItem ) );
    }

    void SurfaceBVH::getTriangle( uint32 triangle, float3& outA, float3& outB, float3& outC ) const
    {
        const size_t first = static_cast<size_t>( triangle ) * 3;
        outA               = _listPosition[_listIndex[first]];
        outB               = _listPosition[_listIndex[first + 1]];
        outC               = _listPosition[_listIndex[first + 2]];
    }

    bool SurfaceBVH::rebuildFromTriangles( vector_reference<const float3> listTriangle )
    {
        const size_t vertexCount = listTriangle.size() - listTriangle.size() % 3;
        const bool   bSame       = _listIndex.size() == vertexCount && _listPosition.size() == vertexCount &&
                                   ( vertexCount == 0 || Memory::compare( _listPosition.data(), listTriangle.data(), vertexCount * sizeof( float3 ) ) == 0 );
        if ( bSame )
            return false;
        vector<uint32> listIndex( vertexCount );
        for ( size_t index = 0; index < vertexCount; ++index )
        {
            listIndex[index] = static_cast<uint32>( index );
        }
        build( vector_reference<const float3>( listTriangle.data(), vertexCount ), listIndex );
        return true;
    }

    optional<SurfaceBVH::RayHit> SurfaceBVH::findNearestHit( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch ) const
    {
        const float3 unitDirection = CharacterGeometryUtil::makeUnitOr( direction, float3::Zero );
        if ( unitDirection == float3::Zero )
            return nullopt;
        _tree.queryRay( origin, unitDirection, maxDistance, inoutListScratch );
        bool    bFound       = false;
        float32 bestDistance = maxDistance;
        RayHit  best{};
        for ( const SlotHandle handle : inoutListScratch )
        {
            float3 a;
            float3 b;
            float3 c;
            getTriangle( handle.index(), a, b, c );
            Ray::TriangleHit triangleHit{};
            if ( Ray::intersectTriangle( Ray{ origin, unitDirection }, a, b, c, bestDistance, triangleHit ) == false )
                continue;
            bestDistance = triangleHit._distance;
            bFound       = true;
            best         = makeSurfaceRayHit( triangleHit, a, b, c, handle.index() );
        }
        if ( bFound == false )
            return nullopt;
        return best;
    }

    bool SurfaceBVH::hasHit( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch ) const
    {
        const float3 unitDirection = CharacterGeometryUtil::makeUnitOr( direction, float3::Zero );
        if ( unitDirection == float3::Zero )
            return false;
        _tree.queryRay( origin, unitDirection, maxDistance, inoutListScratch );
        for ( const SlotHandle handle : inoutListScratch )
        {
            float3 a;
            float3 b;
            float3 c;
            getTriangle( handle.index(), a, b, c );
            Ray::TriangleHit triangleHit{};
            if ( Ray::intersectTriangle( Ray{ origin, unitDirection }, a, b, c, maxDistance, triangleHit ) )
                return true;
        }
        return false;
    }

    void SurfaceBVH::collectHits( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch, vector<RayHit>& outListHit ) const
    {
        outListHit.clear();
        const float3 unitDirection = CharacterGeometryUtil::makeUnitOr( direction, float3::Zero );
        if ( unitDirection == float3::Zero )
            return;
        _tree.queryRay( origin, unitDirection, maxDistance, inoutListScratch );
        for ( const SlotHandle handle : inoutListScratch )
        {
            float3 a;
            float3 b;
            float3 c;
            getTriangle( handle.index(), a, b, c );
            Ray::TriangleHit triangleHit{};
            if ( Ray::intersectTriangle( Ray{ origin, unitDirection }, a, b, c, maxDistance, triangleHit ) == false )
                continue;
            outListHit.push_back( makeSurfaceRayHit( triangleHit, a, b, c, handle.index() ) );
        }
        VectorUtil::sort( outListHit, HitDistanceLess{} );
    }

    optional<SurfaceBVH::ClosestPoint> SurfaceBVH::findClosestPoint( const float3& point, float32 maxDistance, vector<SlotHandle>& inoutListScratch ) const
    {
        // 반지름 안에서 찾았으면 그 밖의 삼각형은 모두 더 멀다. 후보가 나오는 순서는 반지름과 무관해, 거리가 같은 삼각형 가운데 고르는 것(뒤에 나온 것)도 한 번에 훑은 것과 같다.
        for ( const float32 radiusScale : kArrSearchRadiusScale )
        {
            const float32 radius = maxDistance * radiusScale;
            _tree.querySphere( point, radius, inoutListScratch );
            bool         bFound              = false;
            float32      bestDistanceSquared = radius * radius;
            ClosestPoint best{};
            for ( const SlotHandle handle : inoutListScratch )
            {
                float3 a;
                float3 b;
                float3 c;
                getTriangle( handle.index(), a, b, c );
                float32       u               = 0.0f;
                float32       v               = 0.0f;
                const float3  closest         = CharacterGeometryUtil::findClosestPointOnTriangle( point, a, b, c, u, v );
                const float32 distanceSquared = float3::getDistanceSquared( point, closest );
                if ( distanceSquared > bestDistanceSquared )
                    continue;
                bestDistanceSquared = distanceSquared;
                bFound              = true;
                best._point         = closest;
                best._normal        = CharacterGeometryUtil::makeUnitOr( ( b - a ).cross( c - a ), float3::UnitY );
                best._triangle      = handle.index();
                best._baryU         = u;
                best._baryV         = v;
            }
            if ( bFound == false )
                continue;
            best._distance = MathUtil::sqrt( bestDistanceSquared );
            return best;
        }
        return nullopt;
    }
} // namespace sw
