#include "pch.h"

#include "Engine/Character/Fit/SurfaceBVH.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include <algorithm>
#include <cstring>

namespace sw
{
    namespace
    {
        struct SurfaceBVHInternal
        {
            /** @brief 평평한 삼각형도 부피가 있게 상자를 조금 키운다(광선 슬랩 판정의 0 두께 모서리). */
            static constexpr float32 kBoundsPadding = 1.0e-4f;

            struct HitDistanceLess
            {
                bool operator()( const GeometryRayHit& lhs, const GeometryRayHit& rhs ) const { return lhs._distance < rhs._distance; }
            };

            /** @brief 삼각형 @p a @p b @p c 와의 광선 맞음 @p triangleHit 을 부품 @p part 의 삼각형 @p triangle 결과로 옮깁니다. */
            static GeometryRayHit makeRayHit( const RayTriangleHit& triangleHit, const float3& a, const float3& b, const float3& c, uint32 triangle, uint16 part )
            {
                GeometryRayHit hit;
                hit._distance   = triangleHit._distance;
                hit._baryU      = triangleHit._baryU;
                hit._baryV      = triangleHit._baryV;
                hit._triangle   = triangle;
                hit._part       = part;
                hit._normal     = CharacterGeometryUtil::makeUnitOr( ( b - a ).cross( c - a ), float3::UnitY );
                hit._bFrontFace = triangleHit._bFrontFace;
                return hit;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SurfaceBVH::SurfaceBVH()
        : _tree{}
        , _listSurface{}
        , _listTriangleSurface{}
        , _listTriangleLocal{}
        , _listScratchHandle{}
    {
    }

    void SurfaceBVH::clear()
    {
        _tree.clear();
        _listSurface.clear();
        _listTriangleSurface.clear();
        _listTriangleLocal.clear();
    }

    uint32 SurfaceBVH::addSurface( uint16 part, vector_reference<const float3> listPosition, vector_reference<const uint32> listIndex )
    {
        Surface surface;
        surface._listPosition.assign( listPosition.begin(), listPosition.end() );
        surface._listIndex.assign( listIndex.begin(), listIndex.end() );
        surface._part = part;
        _listSurface.push_back( std::move( surface ) );
        return static_cast<uint32>( _listSurface.size() - 1 );
    }

    void SurfaceBVH::setSurfacePositions( uint32 surfaceIndex, vector_reference<const float3> listPosition )
    {
        if ( surfaceIndex >= _listSurface.size() )
            return;
        Surface& surface = _listSurface[surfaceIndex];
        if ( surface._listPosition.size() != listPosition.size() )
            return;
        surface._listPosition.assign( listPosition.begin(), listPosition.end() );
    }

    void SurfaceBVH::build()
    {
        _listTriangleSurface.clear();
        _listTriangleLocal.clear();
        size_t totalTriangleCount = 0;
        for ( const Surface& surface : _listSurface )
        {
            totalTriangleCount += surface._listIndex.size() / 3;
        }
        _listTriangleSurface.reserve( totalTriangleCount );
        _listTriangleLocal.reserve( totalTriangleCount );
        vector<BVHBuildItem> listItem;
        listItem.reserve( totalTriangleCount );
        const float3 padding( SurfaceBVHInternal::kBoundsPadding );
        for ( uint32 surfaceIndex = 0; surfaceIndex < _listSurface.size(); ++surfaceIndex )
        {
            const uint32 triangleCount = static_cast<uint32>( _listSurface[surfaceIndex]._listIndex.size() / 3 );
            for ( uint32 triangle = 0; triangle < triangleCount; ++triangle )
            {
                const uint32 globalTriangle = static_cast<uint32>( _listTriangleSurface.size() );
                _listTriangleSurface.push_back( surfaceIndex );
                _listTriangleLocal.push_back( triangle );
                float3 a;
                float3 b;
                float3 c;
                getTriangle( globalTriangle, a, b, c );
                AABB bounds;
                bounds._min = float3::min( float3::min( a, b ), c ) - padding;
                bounds._max = float3::max( float3::max( a, b ), c ) + padding;
                listItem.push_back( BVHBuildItem{ SlotHandle::make( globalTriangle, 1 ), bounds } );
            }
        }
        _tree.build( std::move( listItem ) );
    }

    void SurfaceBVH::getTriangle( uint32 globalTriangle, float3& outA, float3& outB, float3& outC ) const
    {
        const Surface& surface = _listSurface[_listTriangleSurface[globalTriangle]];
        const size_t   first   = static_cast<size_t>( _listTriangleLocal[globalTriangle] ) * 3;
        outA                   = surface._listPosition[surface._listIndex[first]];
        outB                   = surface._listPosition[surface._listIndex[first + 1]];
        outC                   = surface._listPosition[surface._listIndex[first + 2]];
    }

    bool SurfaceBVH::rebuildFromTriangles( vector_reference<const float3> listTriangle )
    {
        const size_t vertexCount = listTriangle.size() - listTriangle.size() % 3;
        const bool   bSame       = _listSurface.size() == 1 && getTriangleCount() * size_t{ 3 } == vertexCount && _listSurface[0]._listPosition.size() == vertexCount &&
                           ( vertexCount == 0 || std::memcmp( _listSurface[0]._listPosition.data(), listTriangle.data(), vertexCount * sizeof( float3 ) ) == 0 );
        if ( bSame )
            return false;
        clear();
        vector<uint32> listIndex( vertexCount );
        for ( size_t index = 0; index < vertexCount; ++index )
        {
            listIndex[index] = static_cast<uint32>( index );
        }
        (void)addSurface( 0, vector_reference<const float3>( listTriangle.data(), vertexCount ), listIndex );
        build();
        return true;
    }

    bool SurfaceBVH::findNearestHit( const float3& origin, const float3& direction, float32 maxDistance, GeometryRayHit& outHit, uint16 partFilter ) const
    {
        const optional<GeometryRayHit> hit = findNearestHit( origin, direction, maxDistance, _listScratchHandle, partFilter );
        if ( hit.has_value() == false )
            return false;
        outHit = *hit;
        return true;
    }

    optional<GeometryRayHit> SurfaceBVH::findNearestHit( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch,
                                                         uint16 partFilter ) const
    {
        const float3 unitDirection = CharacterGeometryUtil::makeUnitOr( direction, float3::Zero );
        if ( unitDirection == float3::Zero )
            return nullopt;
        _tree.queryRay( origin, unitDirection, maxDistance, inoutListScratch );
        bool           bFound       = false;
        float32        bestDistance = maxDistance;
        GeometryRayHit best{};
        for ( const SlotHandle handle : inoutListScratch )
        {
            const uint32   globalTriangle = handle.index();
            const Surface& surface        = _listSurface[_listTriangleSurface[globalTriangle]];
            if ( partFilter != CharacterGeometryConstant::kNoPart && surface._part != partFilter )
                continue;
            float3 a;
            float3 b;
            float3 c;
            getTriangle( globalTriangle, a, b, c );
            RayTriangleHit triangleHit{};
            if ( Ray::intersectTriangle( Ray{ origin, unitDirection }, a, b, c, bestDistance, triangleHit ) == false )
                continue;
            bestDistance = triangleHit._distance;
            bFound       = true;
            best         = SurfaceBVHInternal::makeRayHit( triangleHit, a, b, c, _listTriangleLocal[globalTriangle], surface._part );
        }
        if ( bFound == false )
            return nullopt;
        return best;
    }

    void SurfaceBVH::collectHits( const float3& origin, const float3& direction, float32 maxDistance, vector<SlotHandle>& inoutListScratch, vector<GeometryRayHit>& outListHit,
                                  uint16 partFilter ) const
    {
        outListHit.clear();
        const float3 unitDirection = CharacterGeometryUtil::makeUnitOr( direction, float3::Zero );
        if ( unitDirection == float3::Zero )
            return;
        _tree.queryRay( origin, unitDirection, maxDistance, inoutListScratch );
        for ( const SlotHandle handle : inoutListScratch )
        {
            const uint32   globalTriangle = handle.index();
            const Surface& surface        = _listSurface[_listTriangleSurface[globalTriangle]];
            if ( partFilter != CharacterGeometryConstant::kNoPart && surface._part != partFilter )
                continue;
            float3 a;
            float3 b;
            float3 c;
            getTriangle( globalTriangle, a, b, c );
            RayTriangleHit triangleHit{};
            if ( Ray::intersectTriangle( Ray{ origin, unitDirection }, a, b, c, maxDistance, triangleHit ) == false )
                continue;
            outListHit.push_back( SurfaceBVHInternal::makeRayHit( triangleHit, a, b, c, _listTriangleLocal[globalTriangle], surface._part ) );
        }
        VectorUtil::sort( outListHit, SurfaceBVHInternal::HitDistanceLess{} );
    }

    bool SurfaceBVH::findClosestPoint( const float3& point, float32 maxDistance, GeometryClosestPoint& outClosest, uint16 partFilter ) const
    {
        const optional<GeometryClosestPoint> closest = findClosestPoint( point, maxDistance, _listScratchHandle, partFilter );
        if ( closest.has_value() == false )
            return false;
        outClosest = *closest;
        return true;
    }

    optional<GeometryClosestPoint> SurfaceBVH::findClosestPoint( const float3& point, float32 maxDistance, vector<SlotHandle>& inoutListScratch, uint16 partFilter ) const
    {
        _tree.querySphere( point, maxDistance, inoutListScratch );
        bool                 bFound              = false;
        float32              bestDistanceSquared = maxDistance * maxDistance;
        GeometryClosestPoint best{};
        for ( const SlotHandle handle : inoutListScratch )
        {
            const uint32   globalTriangle = handle.index();
            const Surface& surface        = _listSurface[_listTriangleSurface[globalTriangle]];
            if ( partFilter != CharacterGeometryConstant::kNoPart && surface._part != partFilter )
                continue;
            float3 a;
            float3 b;
            float3 c;
            getTriangle( globalTriangle, a, b, c );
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
            best._triangle      = _listTriangleLocal[globalTriangle];
            best._part          = surface._part;
            best._baryU         = u;
            best._baryV         = v;
        }
        if ( bFound == false )
            return nullopt;
        best._distance = MathUtil::sqrt( bestDistanceSquared );
        return best;
    }
} // namespace sw
