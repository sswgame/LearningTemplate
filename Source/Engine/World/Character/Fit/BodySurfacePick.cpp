#include "pch.h"

#include "Engine/World/Character/Fit/BodySurfacePick.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

namespace sw
{
    void BodySurfacePick::build( vector_reference<const MeshVertex> vertices, vector_reference<const MeshMorphTarget> morphTargets, vector_reference<const float32> morphWeights,
                                 vector_reference<const MeshSkinVertex> skins, const vector<float4x4>& palettes, const float4x4& world, BodySurfacePick& outSurface,
                                 vector_reference<const uint8> vertexMasks )
    {
        const bool bSkinned    = skins.size() == vertices.size() && palettes.empty() == false;
        outSurface._vertexList = vertices;
        outSurface._positionList.resize( vertices.size() );
        // 모프는 레스트(바인드) 자리에 먼저 더한다 — 스키닝 컴퓨트와 같은 차례다. 그 자리를 _positionList 에 잠시 둔다.
        for ( size_t index = 0; index < vertices.size(); ++index )
        {
            outSurface._positionList[index] = vertices[index].getPosition();
        }
        if ( morphWeights.size() == morphTargets.size() )
        {
            for ( size_t target = 0; target < morphTargets.size(); ++target )
            {
                const float32 weight = morphWeights[target];
                if ( weight == 0.0f )
                    continue;
                for ( const MeshMorphDelta& delta : morphTargets[target]._deltas )
                {
                    if ( delta._vertexIndex < outSurface._positionList.size() )
                        outSurface._positionList[delta._vertexIndex] += delta._position * weight;
                }
            }
        }
        // 길이가 다른 마스크(다시 읽은 메시의 정점 수가 달라졌다)는 쓰지 않는다.
        const bool bMasked = vertexMasks.size() == vertices.size();
        for ( size_t index = 0; index < vertices.size(); ++index )
        {
            if ( bMasked && vertexMasks[index] == 0 )
                continue;
            MeshVertex   vertex = vertices[index];
            const float3 rest   = outSurface._positionList[index];
            vertex.setPosition( rest );
            if ( bSkinned )
                MeshSkinBinding::skinVertex( palettes, skins[index], vertex );
            outSurface._positionList[index] = float3::transform( vertex.getPosition(), world );
        }
    }

    void BodySurfacePick::refresh( const Mesh& mesh, const vector<float32>& morphWeights, const vector<float4x4>& palettes, const float4x4& world,
                                   const vector<uint8>& vertexMasks )
    {
        const bool bSameInput = _builtContentID.isValid() && _builtContentID == mesh.getContentID() && _builtWorld == world && _builtPalettes == palettes && _builtMorphWeights == morphWeights &&
                                _builtVertexMasks == vertexMasks;
        if ( bSameInput )
            return;
        build( mesh.getCPUView().getVertices(), mesh.getMorphTargets(), morphWeights, mesh.getSkinVertices(), palettes, world, *this, vertexMasks );
        _indexList         = mesh.getIndices();
        _sections          = mesh.getSections();
        _builtContentID    = mesh.getContentID();
        _builtWorld        = world;
        _builtPalettes     = palettes;
        _builtMorphWeights = morphWeights;
        _builtVertexMasks  = vertexMasks;
    }

    optional<uint32> BodySurfaceHit::findSection( vector_reference<const MeshSection> sections, uint32 triangle )
    {
        const uint32 firstIndex = triangle * 3u;
        for ( uint32 index = 0; index < static_cast<uint32>( sections.size() ); ++index )
        {
            const MeshSection& section = sections[index];
            if ( section._firstIndex <= firstIndex && firstIndex < section._firstIndex + section._indexCount )
                return index;
        }
        return nullopt;
    }

    bool BodySurfaceHit::pick( vector_reference<const BodySurfacePick> surfaces, const float3& origin, const float3& direction, BodySurfaceHit& outHit )
    {
        bool bHit = false;
        for ( uint32 surfaceIndex = 0; surfaceIndex < static_cast<uint32>( surfaces.size() ); ++surfaceIndex )
        {
            const BodySurfacePick&                   surface   = surfaces[surfaceIndex];
            const vector<float3>&                    positions = surface._positionList;
            const vector_reference<const MeshVertex> vertices  = surface._vertexList;
            const vector_reference<const uint32>     indices   = surface._indexList;
            for ( uint32 triangle = 0; triangle * 3u + 2u < static_cast<uint32>( indices.size() ); ++triangle )
            {
                const uint32 a        = indices[static_cast<size_t>( triangle ) * 3u];
                const uint32 b        = indices[static_cast<size_t>( triangle ) * 3u + 1u];
                const uint32 c        = indices[static_cast<size_t>( triangle ) * 3u + 2u];
                const bool   bInRange = a < positions.size() && b < positions.size() && c < positions.size();
                if ( bInRange == false )
                    continue;
                RayTriangleHit triangleHit{};
                if ( Ray::intersectTriangle( Ray{ origin, direction }, positions[a], positions[b], positions[c], MathUtil::kMaxFloat, triangleHit ) == false )
                    continue;
                const float32 distance = triangleHit._distance;
                if ( bHit && distance >= outHit._distance )
                    continue;
                // u 는 둘째, v 는 셋째 꼭짓점의 무게다(`RayTriangleHit`).
                const float32 u   = triangleHit._baryU;
                const float32 v   = triangleHit._baryV;
                const float32 w   = 1.0f - u - v;
                const float2  uvA = vertices[a].getUV();
                const float2  uvB = vertices[b].getUV();
                const float2  uvC = vertices[c].getUV();
                outHit._distance  = distance;
                outHit._position  = origin + direction * distance;
                outHit._uv        = float2{ uvA._x * w + uvB._x * u + uvC._x * v, uvA._y * w + uvB._y * u + uvC._y * v };
                outHit._surface   = surfaceIndex;
                outHit._triangle  = triangle;
                outHit._section   = findSection( surface._sections, triangle );
                bHit              = true;
            }
        }
        return bHit;
    }
} // namespace sw
