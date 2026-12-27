#include "pch.h"

#include "Engine/World/Character/Fit/SurfaceBinding.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/SurfaceBVH.h"

namespace sw
{
    namespace
    {
        struct SurfaceBindingInternal
        {
            static constexpr uint32 kMaxBlendedJoint = CharacterGeometryConstant::kMaxSkinInfluence * 3;

            static float3 computeInterpolatedNormal( const AppearanceGeometry& source, uint32 indexA, uint32 indexB, uint32 indexC, float32 u, float32 v )
            {
                if ( source._normalList.size() == source._positionList.size() )
                {
                    const float3 blended = CharacterGeometryUtil::interpolateBarycentric( source._normalList[indexA], source._normalList[indexB], source._normalList[indexC], u, v );
                    return CharacterGeometryUtil::makeUnitOr( blended, float3::UnitY );
                }
                const float3& a = source._positionList[indexA];
                return CharacterGeometryUtil::makeUnitOr( ( source._positionList[indexB] - a ).cross( source._positionList[indexC] - a ), float3::UnitY );
            }
        };
    } // namespace

    void SurfaceBinding::bindPoints( const AppearanceGeometry& source, const SurfaceBVH& sourceBVH, vector_reference<const float3> points, float32 maxDistance,
                                     vector<SurfaceBinding>& outBindings )
    {
        outBindings.assign( points.size(), SurfaceBinding{} );
        vector<SlotHandle> scratchList;
        for ( size_t pointIndex = 0; pointIndex < points.size(); ++pointIndex )
        {
            const optional<GeometryClosestPoint> closest = sourceBVH.findClosestPoint( points[pointIndex], maxDistance, scratchList );
            if ( closest.has_value() == false )
                continue;
            SurfaceBinding& binding = outBindings[pointIndex];
            binding._triangle       = closest->_triangle;
            binding._baryU          = closest->_baryU;
            binding._baryV          = closest->_baryV;
            const uint32 indexA     = source.getCornerVertexIndex( closest->_triangle, 0 );
            const uint32 indexB     = source.getCornerVertexIndex( closest->_triangle, 1 );
            const uint32 indexC     = source.getCornerVertexIndex( closest->_triangle, 2 );
            const float3 normal     = SurfaceBindingInternal::computeInterpolatedNormal( source, indexA, indexB, indexC, closest->_baryU, closest->_baryV );
            binding._normalOffset   = ( points[pointIndex] - closest->_point ).dot( normal );
            binding._bBound         = SW_TRUE;
        }
    }

    float3 SurfaceBinding::evaluatePoint( const AppearanceGeometry& source, const SurfaceBinding& binding )
    {
        const uint32 indexA = source.getCornerVertexIndex( binding._triangle, 0 );
        const uint32 indexB = source.getCornerVertexIndex( binding._triangle, 1 );
        const uint32 indexC = source.getCornerVertexIndex( binding._triangle, 2 );
        const float3 surfacePoint =
            CharacterGeometryUtil::interpolateBarycentric( source._positionList[indexA], source._positionList[indexB], source._positionList[indexC], binding._baryU, binding._baryV );
        const float3 normal = SurfaceBindingInternal::computeInterpolatedNormal( source, indexA, indexB, indexC, binding._baryU, binding._baryV );
        return surfacePoint + normal * binding._normalOffset;
    }

    void SurfaceBinding::transferMorphs( const AppearanceGeometry& source, vector_reference<const SurfaceBinding> bindings, AppearanceGeometry& inoutTarget )
    {
        const uint32 targetVertexCount = inoutTarget.getVertexCount();
        for ( const GeometryMorphTarget& sourceMorph : source._morphs )
        {
            GeometryMorphTarget transferred;
            transferred._name = sourceMorph._name;
            transferred._positionDeltas.assign( targetVertexCount, float3::Zero );
            const bool bHasNormalDelta = sourceMorph._normalDeltas.size() == source._positionList.size();
            if ( bHasNormalDelta )
                transferred._normalDeltas.assign( targetVertexCount, float3::Zero );
            for ( uint32 vertex = 0; vertex < targetVertexCount && vertex < bindings.size(); ++vertex )
            {
                const SurfaceBinding& binding = bindings[vertex];
                if ( binding._bBound == SW_FALSE )
                    continue;
                const uint32 indexA                 = source.getCornerVertexIndex( binding._triangle, 0 );
                const uint32 indexB                 = source.getCornerVertexIndex( binding._triangle, 1 );
                const uint32 indexC                 = source.getCornerVertexIndex( binding._triangle, 2 );
                transferred._positionDeltas[vertex] = CharacterGeometryUtil::interpolateBarycentric(
                    sourceMorph._positionDeltas[indexA], sourceMorph._positionDeltas[indexB], sourceMorph._positionDeltas[indexC], binding._baryU, binding._baryV );
                if ( bHasNormalDelta )
                {
                    transferred._normalDeltas[vertex] = CharacterGeometryUtil::interpolateBarycentric(
                        sourceMorph._normalDeltas[indexA], sourceMorph._normalDeltas[indexB], sourceMorph._normalDeltas[indexC], binding._baryU, binding._baryV );
                }
            }
            GeometryMorphTarget* pExisting = VectorUtil::findBy<&GeometryMorphTarget::_name>( inoutTarget._morphs, transferred._name );
            if ( pExisting != nullptr )
                *pExisting = std::move( transferred );
            else
                inoutTarget._morphs.push_back( std::move( transferred ) );
        }
    }

    void SurfaceBinding::transferSkinWeights( const AppearanceGeometry& source, vector_reference<const SurfaceBinding> bindings, AppearanceGeometry& inoutTarget )
    {
        if ( source.isSkinned() == false )
            return;
        const uint32 targetVertexCount = inoutTarget.getVertexCount();
        inoutTarget._skins.resize( targetVertexCount );
        for ( uint32 vertex = 0; vertex < targetVertexCount && vertex < bindings.size(); ++vertex )
        {
            const SurfaceBinding& binding = bindings[vertex];
            if ( binding._bBound == SW_FALSE )
                continue;
            uint16        joints[SurfaceBindingInternal::kMaxBlendedJoint]{};
            float32       weights[SurfaceBindingInternal::kMaxBlendedJoint]{};
            uint32        jointCount       = 0;
            const float32 cornerWeights[3] = { 1.0f - binding._baryU - binding._baryV, binding._baryU, binding._baryV };
            for ( uint32 corner = 0; corner < 3; ++corner )
            {
                const SkinInfluence& influence = source._skins[source.getCornerVertexIndex( binding._triangle, corner )];
                for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
                {
                    const float32 weight = influence._weights[slot] * cornerWeights[corner];
                    if ( weight <= 0.0f )
                        continue;
                    uint32 found = jointCount;
                    for ( uint32 existing = 0; existing < jointCount; ++existing )
                    {
                        if ( joints[existing] == influence._jointArray[slot] )
                        {
                            found = existing;
                            break;
                        }
                    }
                    if ( found == jointCount )
                    {
                        joints[jointCount]  = influence._jointArray[slot];
                        weights[jointCount] = 0.0f;
                        ++jointCount;
                    }
                    weights[found] += weight;
                }
            }
            // 큰 가중치 넷만 남긴다(선택 정렬이며 많아야 열둘이다).
            SkinInfluence result;
            float32       total = 0.0f;
            for ( uint32 slot = 0; slot < CharacterGeometryConstant::kMaxSkinInfluence; ++slot )
            {
                uint32  bestIndex  = jointCount;
                float32 bestWeight = 0.0f;
                for ( uint32 candidate = 0; candidate < jointCount; ++candidate )
                {
                    if ( weights[candidate] > bestWeight )
                    {
                        bestWeight = weights[candidate];
                        bestIndex  = candidate;
                    }
                }
                if ( bestIndex == jointCount )
                    break;
                result._jointArray[slot] = joints[bestIndex];
                result._weights[slot]    = bestWeight;
                total += bestWeight;
                weights[bestIndex] = 0.0f;
            }
            if ( total > 0.0f )
            {
                for ( float32& weight : result._weights )
                {
                    weight /= total;
                }
            }
            inoutTarget._skins[vertex] = result;
        }
    }
} // namespace sw
