#include "pch.h"

#include "Engine/Rendering/Graphics/Mesh/MeshletSet.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include <meshoptimizer.h>

namespace sw
{
    bool MeshletSet::isEligible( const Mesh& mesh )
    {
        const bool bDeforms = mesh.isDynamic() || mesh.hasSkin() || mesh.getMorphTargetCount() > 0 || mesh.findVertexAnimation() != nullptr || mesh.isGPUMorphEnabled();
        return bDeforms == false && mesh.getIndexCount() / 3u >= kMinMeshTriangles;
    }

    void MeshletSet::collectBoundaries( const Mesh& mesh, vector<uint32>& outListBoundary )
    {
        outListBoundary.clear();
        for ( const MeshSection& section : mesh.getSections() )
        {
            outListBoundary.push_back( section._firstIndex );
            outListBoundary.push_back( section._firstIndex + section._indexCount );
        }
        for ( const MeshLOD& lod : mesh.getLODs() )
        {
            outListBoundary.push_back( lod._firstIndex );
            outListBoundary.push_back( lod._firstIndex + lod._indexCount );
            for ( const MeshLODSectionRange& range : lod._listSectionRange )
            {
                outListBoundary.push_back( range._firstIndex );
                outListBoundary.push_back( range._firstIndex + range._indexCount );
            }
        }
        VectorUtil::sortUnique( outListBoundary );
    }

    void MeshletSet::build( span<const MeshVertex> listVertex, span<const MeshVertex> listLODVertex, span<const uint32> listIndex, span<const uint32> listLODIndex,
                            span<const uint32> listBoundary )
    {
        constexpr uint32 kMeshletIndexCount = kTrianglesPerMeshlet * 3u;
        const uint32     lod0IndexCount     = static_cast<uint32>( listIndex.size() );
        const uint32     drawIndexCount     = lod0IndexCount + static_cast<uint32>( listLODIndex.size() );
        const uint32     lod0VertexCount    = static_cast<uint32>( listVertex.size() );

        _listMeshlet.clear();
        _listMeshlet.reserve( drawIndexCount / kMeshletIndexCount + listBoundary.size() + 1u );
        size_t boundaryCursor = 0;
        uint32 rangeStart     = 0;
        while ( rangeStart < drawIndexCount )
        {
            while ( boundaryCursor < listBoundary.size() && listBoundary[boundaryCursor] <= rangeStart )
            {
                ++boundaryCursor;
            }
            const bool bLOD     = rangeStart >= lod0IndexCount;
            uint32     rangeEnd = MathUtil::min( rangeStart + kMeshletIndexCount, bLOD ? drawIndexCount : lod0IndexCount );
            if ( boundaryCursor < listBoundary.size() )
                rangeEnd = MathUtil::min( rangeEnd, listBoundary[boundaryCursor] );

            // meshopt 는 정점 배열 안 번호를 받는다 — 낮은 단계 인덱스는 그릴 정점 번호라 LOD 0 정점 수를 뺀다.
            const span<const MeshVertex> listPosition = bLOD ? listLODVertex : listVertex;
            const uint32*                pSource      = bLOD ? listLODIndex.data() + ( rangeStart - lod0IndexCount ) : listIndex.data() + rangeStart;
            const uint32                 vertexBase   = bLOD ? lod0VertexCount : 0u;
            const uint32                 indexCount   = rangeEnd - rangeStart;
            uint32                       arrIndex[kMeshletIndexCount];
            for ( uint32 index = 0; index < indexCount; ++index )
            {
                arrIndex[index] = pSource[index] - vertexBase;
            }
            const meshopt_Bounds bounds = meshopt_computeClusterBounds( arrIndex, indexCount, listPosition[0]._arrPosition, listPosition.size(), sizeof( MeshVertex ) );

            shadermath::GPUMeshlet meshlet{};
            meshlet._center     = float3{ bounds.center[0], bounds.center[1], bounds.center[2] };
            meshlet._radius     = bounds.radius;
            meshlet._coneAxis   = float3{ bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2] };
            meshlet._coneCutoff = bounds.cone_cutoff;
            meshlet._firstIndex = rangeStart;
            meshlet._indexCount = indexCount;
            _listMeshlet.push_back( meshlet );
            rangeStart = rangeEnd;
        }
    }

    span<const shadermath::GPUMeshlet> MeshletSet::find( uint32 firstIndex, uint32 indexCount ) const
    {
        const auto   itFirst = std::lower_bound( _listMeshlet.begin(), _listMeshlet.end(), firstIndex,
                                                 []( const shadermath::GPUMeshlet& meshlet, uint32 value )
          { return meshlet._firstIndex < value; } );
        const size_t first   = static_cast<size_t>( itFirst - _listMeshlet.begin() );
        const uint32 end     = firstIndex + indexCount;
        uint32       covered = firstIndex;
        size_t       last    = first;
        while ( last < _listMeshlet.size() && covered < end )
        {
            if ( _listMeshlet[last]._firstIndex != covered )
                break;
            covered += _listMeshlet[last]._indexCount;
            ++last;
        }
        if ( indexCount == 0 || covered != end )
            return {};
        return span<const shadermath::GPUMeshlet>( _listMeshlet.data() + first, last - first );
    }
} // namespace sw
