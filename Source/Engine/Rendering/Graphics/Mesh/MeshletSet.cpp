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

    void MeshletSet::collectBoundaries( const Mesh& mesh, vector<uint32>& outBoundaries )
    {
        outBoundaries.clear();
        for ( const MeshSection& section : mesh.getSections() )
        {
            outBoundaries.push_back( section._firstIndex );
            outBoundaries.push_back( section._firstIndex + section._indexCount );
        }
        for ( const MeshLOD& lod : mesh.getLODs() )
        {
            outBoundaries.push_back( lod._firstIndex );
            outBoundaries.push_back( lod._firstIndex + lod._indexCount );
            for ( const MeshLODSectionRange& range : lod._sectionRanges )
            {
                outBoundaries.push_back( range._firstIndex );
                outBoundaries.push_back( range._firstIndex + range._indexCount );
            }
        }
        VectorUtil::sortUnique( outBoundaries );
    }

    void MeshletSet::build( span<const MeshVertex> vertices, span<const MeshVertex> lodVertices, span<const uint32> indexList, span<const uint32> lodIndices,
                            span<const uint32> boundaries )
    {
        constexpr uint32 kMeshletIndexCount = kTrianglesPerMeshlet * 3u;
        const uint32     lod0IndexCount     = static_cast<uint32>( indexList.size() );
        const uint32     drawIndexCount     = lod0IndexCount + static_cast<uint32>( lodIndices.size() );
        const uint32     lod0VertexCount    = static_cast<uint32>( vertices.size() );

        _meshletList.clear();
        _meshletList.reserve( drawIndexCount / kMeshletIndexCount + boundaries.size() + 1u );
        size_t boundaryCursor = 0;
        uint32 rangeStart     = 0;
        while ( rangeStart < drawIndexCount )
        {
            while ( boundaryCursor < boundaries.size() && boundaries[boundaryCursor] <= rangeStart )
            {
                ++boundaryCursor;
            }
            const bool bLOD     = rangeStart >= lod0IndexCount;
            uint32     rangeEnd = MathUtil::min( rangeStart + kMeshletIndexCount, bLOD ? drawIndexCount : lod0IndexCount );
            if ( boundaryCursor < boundaries.size() )
                rangeEnd = MathUtil::min( rangeEnd, boundaries[boundaryCursor] );

            // meshopt 는 정점 배열 안 번호를 받는다 — 낮은 단계 인덱스는 그릴 정점 번호라 LOD 0 정점 수를 뺀다.
            const span<const MeshVertex> positions  = bLOD ? lodVertices : vertices;
            const uint32*                pSource    = bLOD ? lodIndices.data() + ( rangeStart - lod0IndexCount ) : indexList.data() + rangeStart;
            const uint32                 vertexBase = bLOD ? lod0VertexCount : 0u;
            const uint32                 indexCount = rangeEnd - rangeStart;
            uint32                       indexArray[kMeshletIndexCount];
            for ( uint32 index = 0; index < indexCount; ++index )
            {
                indexArray[index] = pSource[index] - vertexBase;
            }
            const meshopt_Bounds bounds = meshopt_computeClusterBounds( indexArray, indexCount, positions[0]._positionArray, positions.size(), sizeof( MeshVertex ) );

            shadermath::GPUMeshlet meshlet{};
            meshlet._center     = float3{ bounds.center[0], bounds.center[1], bounds.center[2] };
            meshlet._radius     = bounds.radius;
            meshlet._coneAxis   = float3{ bounds.cone_axis[0], bounds.cone_axis[1], bounds.cone_axis[2] };
            meshlet._coneCutoff = bounds.cone_cutoff;
            meshlet._firstIndex = rangeStart;
            meshlet._indexCount = indexCount;
            _meshletList.push_back( meshlet );
            rangeStart = rangeEnd;
        }
    }

    span<const shadermath::GPUMeshlet> MeshletSet::find( uint32 firstIndex, uint32 indexCount ) const
    {
        const auto   itFirst = std::lower_bound( _meshletList.begin(), _meshletList.end(), firstIndex,
                                                 []( const shadermath::GPUMeshlet& meshlet, uint32 value )
        { return meshlet._firstIndex < value; } );
        const size_t first   = static_cast<size_t>( itFirst - _meshletList.begin() );
        const uint32 end     = firstIndex + indexCount;
        uint32       covered = firstIndex;
        size_t       last    = first;
        while ( last < _meshletList.size() && covered < end )
        {
            if ( _meshletList[last]._firstIndex != covered )
                break;
            covered += _meshletList[last]._indexCount;
            ++last;
        }
        if ( indexCount == 0 || covered != end )
            return {};
        return span<const shadermath::GPUMeshlet>( _meshletList.data() + first, last - first );
    }
} // namespace sw
