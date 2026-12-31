#include "pch.h"

#include "Engine/World/Character/Fit/SurfaceBinding.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/SurfaceBVH.h"

namespace sw
{
    namespace
    {
        float3 computeInterpolatedNormal( const AppearanceGeometry& source, uint32 indexA, uint32 indexB, uint32 indexC, float32 u, float32 v )
        {
            if ( source._listNormal.size() == source._listPosition.size() )
            {
                const float3 blended = CharacterGeometryUtil::interpolateBarycentric( source._listNormal[indexA], source._listNormal[indexB], source._listNormal[indexC], u, v );
                return CharacterGeometryUtil::makeUnitOr( blended, float3::UnitY );
            }
            const float3& a = source._listPosition[indexA];
            return CharacterGeometryUtil::makeUnitOr( ( source._listPosition[indexB] - a ).cross( source._listPosition[indexC] - a ), float3::UnitY );
        }
    } // namespace

    void SurfaceBinding::bindPoints( const AppearanceGeometry& source, const SurfaceBVH& sourceBVH, vector_reference<const float3> listPoint, float32 maxDistance,
                                     vector<SurfaceBinding>& outListBinding )
    {
        outListBinding.assign( listPoint.size(), SurfaceBinding{} );
        vector<SlotHandle> listScratch;
        for ( size_t pointIndex = 0; pointIndex < listPoint.size(); ++pointIndex )
        {
            const optional<SurfaceBVH::ClosestPoint> closest = sourceBVH.findClosestPoint( listPoint[pointIndex], maxDistance, listScratch );
            if ( closest.has_value() == false )
                continue;
            SurfaceBinding& binding = outListBinding[pointIndex];
            binding._triangle       = closest->_triangle;
            binding._baryU          = closest->_baryU;
            binding._baryV          = closest->_baryV;
            const uint32 indexA     = source.getCornerVertexIndex( closest->_triangle, 0 );
            const uint32 indexB     = source.getCornerVertexIndex( closest->_triangle, 1 );
            const uint32 indexC     = source.getCornerVertexIndex( closest->_triangle, 2 );
            const float3 normal     = computeInterpolatedNormal( source, indexA, indexB, indexC, closest->_baryU, closest->_baryV );
            binding._normalOffset   = ( listPoint[pointIndex] - closest->_point ).dot( normal );
            binding._bBound         = SW_TRUE;
        }
    }
} // namespace sw
