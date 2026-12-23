#include "pch.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodySurfacePick.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

namespace sw::editor
{
    void BodySurfacePick::build( vector_reference<const MeshVertex> listVertex, vector_reference<const MeshMorphTarget> listMorphTarget, vector_reference<const float32> listMorphWeight,
                                 vector_reference<const MeshSkinVertex> listSkin, span<const float4x4> listPalette, const float4x4& world, BodySurfacePick& outSurface,
                                 vector_reference<const uint8> listVertexMask )
    {
        const bool bSkinned    = listSkin.size() == listVertex.size() && listPalette.empty() == false;
        outSurface._listVertex = listVertex;
        outSurface._listPosition.resize( listVertex.size() );
        // 모프는 레스트(바인드) 자리에 먼저 더한다 — 스키닝 컴퓨트와 같은 차례다. 그 자리를 _listPosition 에 잠시 둔다.
        for ( size_t index = 0; index < listVertex.size(); ++index )
        {
            outSurface._listPosition[index] = listVertex[index].getPosition();
        }
        if ( listMorphWeight.size() == listMorphTarget.size() )
        {
            for ( size_t target = 0; target < listMorphTarget.size(); ++target )
            {
                const float32 weight = listMorphWeight[target];
                if ( weight == 0.0f )
                    continue;
                for ( const MeshMorphDelta& delta : listMorphTarget[target]._listDelta )
                {
                    if ( delta._vertexIndex < outSurface._listPosition.size() )
                        outSurface._listPosition[delta._vertexIndex] += delta._position * weight;
                }
            }
        }
        // 길이가 다른 마스크(다시 읽은 메시의 정점 수가 달라졌다)는 쓰지 않는다.
        const bool bMasked = listVertexMask.size() == listVertex.size();
        for ( size_t index = 0; index < listVertex.size(); ++index )
        {
            if ( bMasked && listVertexMask[index] == 0 )
                continue;
            MeshVertex   vertex = listVertex[index];
            const float3 rest   = outSurface._listPosition[index];
            vertex.setPosition( rest );
            if ( bSkinned )
                MeshSkinBinding::skinVertex( listPalette, listSkin[index], vertex );
            outSurface._listPosition[index] = float3::transform( vertex.getPosition(), world );
        }
    }

    void BodySurfacePick::refresh( const Mesh& mesh, const vector<float32>& listMorphWeight, span<const float4x4> listPalette, const float4x4& world,
                                   const vector<uint8>& listVertexMask )
    {
        const bool bSamePalette = std::equal( _listBuiltPalette.begin(), _listBuiltPalette.end(), listPalette.begin(), listPalette.end() );
        const bool bSameInput   = _builtContentID.isValid() && _builtContentID == mesh.getContentID() && _builtWorld == world && bSamePalette && _listBuiltMorphWeight == listMorphWeight &&
                                _listBuiltVertexMask == listVertexMask;
        if ( bSameInput )
            return;
        build( mesh.getCPUView().getVertices(), mesh.getMorphTargets(), listMorphWeight, mesh.getSkinVertices(), listPalette, world, *this, listVertexMask );
        _listIndex      = mesh.getIndices();
        _listSection    = mesh.getSections();
        _builtContentID = mesh.getContentID();
        _builtWorld     = world;
        _listBuiltPalette.assign( listPalette.begin(), listPalette.end() );
        _listBuiltMorphWeight = listMorphWeight;
        _listBuiltVertexMask  = listVertexMask;
    }

    optional<uint32> BodySurfaceHit::findSection( vector_reference<const MeshSection> listSection, uint32 triangle )
    {
        const uint32 firstIndex = triangle * 3u;
        for ( uint32 index = 0; index < static_cast<uint32>( listSection.size() ); ++index )
        {
            const MeshSection& section = listSection[index];
            if ( section._firstIndex <= firstIndex && firstIndex < section._firstIndex + section._indexCount )
                return index;
        }
        return nullopt;
    }

    bool BodySurfaceHit::pick( vector_reference<const BodySurfacePick> listSurface, const float3& origin, const float3& direction, BodySurfaceHit& outHit )
    {
        bool bHit = false;
        for ( uint32 surfaceIndex = 0; surfaceIndex < static_cast<uint32>( listSurface.size() ); ++surfaceIndex )
        {
            const BodySurfacePick&                   surface      = listSurface[surfaceIndex];
            const vector<float3>&                    listPosition = surface._listPosition;
            const vector_reference<const MeshVertex> listVertex   = surface._listVertex;
            const vector_reference<const uint32>     listIndex    = surface._listIndex;
            for ( uint32 triangle = 0; triangle * 3u + 2u < static_cast<uint32>( listIndex.size() ); ++triangle )
            {
                const uint32 a        = listIndex[static_cast<size_t>( triangle ) * 3u];
                const uint32 b        = listIndex[static_cast<size_t>( triangle ) * 3u + 1u];
                const uint32 c        = listIndex[static_cast<size_t>( triangle ) * 3u + 2u];
                const bool   bInRange = a < listPosition.size() && b < listPosition.size() && c < listPosition.size();
                if ( bInRange == false )
                    continue;
                RayTriangleHit triangleHit{};
                if ( Ray::intersectTriangle( Ray{ origin, direction }, listPosition[a], listPosition[b], listPosition[c], MathUtil::kMaxFloat, triangleHit ) == false )
                    continue;
                const float32 distance = triangleHit._distance;
                if ( bHit && distance >= outHit._distance )
                    continue;
                // u 는 둘째, v 는 셋째 꼭짓점의 무게다(`RayTriangleHit`).
                const float32 u   = triangleHit._baryU;
                const float32 v   = triangleHit._baryV;
                const float32 w   = 1.0f - u - v;
                const float2  uvA = listVertex[a].getUV();
                const float2  uvB = listVertex[b].getUV();
                const float2  uvC = listVertex[c].getUV();
                outHit._distance  = distance;
                outHit._position  = origin + direction * distance;
                outHit._uv        = float2{ uvA._x * w + uvB._x * u + uvC._x * v, uvA._y * w + uvB._y * u + uvC._y * v };
                outHit._surface   = surfaceIndex;
                outHit._triangle  = triangle;
                outHit._section   = findSection( surface._listSection, triangle );
                bHit              = true;
            }
        }
        return bHit;
    }
} // namespace sw::editor
