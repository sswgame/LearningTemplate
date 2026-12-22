/**
 * @file MeshTestShapes.h
 * @brief 메시 · GPU 풀 테스트가 함께 쓰는 작은 메시 모양(삼각형 · 넓은 메시 · 사각형 정점 · 정점 애니메이션 큐브)입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"

namespace sw::test
{
    struct MeshTestShapes
    {
        /** @brief 삼각형 하나짜리 Packed 메시입니다. */
        static shared_ptr<Mesh> makeTriangle()
        {
            const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            vector<MeshVertex>     listVertex( 3 );
            listVertex[1]._arrPosition[0] = 1.0f;
            listVertex[2]._arrPosition[1] = 1.0f;
            const bool bSet               = mesh->setGeometry( std::move( listVertex ), vector<uint32>{ 0, 1, 2 } ); // 값 셋 · 인덱스 셋 — 늘 맞다
            SW_ASSERT( bSet );
            (void)bSet;
            return mesh;
        }

        /** @brief 정점 @p vertexCount 개(삼각형 하나만 그린다)짜리 Packed 메시입니다. 풀 용량을 채우는 데 쓴다. */
        static shared_ptr<Mesh> makeWideMesh( uint32 vertexCount )
        {
            const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
            const bool             bSet = mesh->setGeometry( vector<MeshVertex>( vertexCount ), vector<uint32>{ 0, 1, 2 } );
            SW_ASSERT( bSet );
            (void)bSet;
            return mesh;
        }

        /** @brief 정점 넷을 나눠 쓰는 사각형(삼각형 둘, 인덱스 0 1 2 · 0 2 3)의 정점입니다. */
        static vector<MeshVertex> makeQuadVertices()
        {
            vector<MeshVertex> listVertex( 4 );
            const float32      arrPosition[4][2] = {
                {0.0f, 0.0f},
                {1.0f, 0.0f},
                {1.0f, 1.0f},
                {0.0f, 1.0f}
            };
            for ( size_t index = 0; index < listVertex.size(); ++index )
            {
                listVertex[index]._arrPosition[0] = arrPosition[index][0];
                listVertex[index]._arrPosition[1] = arrPosition[index][1];
                listVertex[index]._arrNormal[2]   = 1.0f;
                listVertex[index]._arrUV[0]       = arrPosition[index][0];
                listVertex[index]._arrUV[1]       = 1.0f - arrPosition[index][1];
                listVertex[index]._arrColor[3]    = 1.0f;
            }
            return listVertex;
        }

        /** @brief 프레임 @p frameCount 개짜리 정점 애니메이션을 단 큐브입니다(원소 = 프레임 × 정점 24). 프레임마다 y 로 1 씩 오른다. */
        static shared_ptr<Mesh> makeAnimatedCube( uint32 frameCount )
        {
            shared_ptr<Mesh> mesh = PrimitiveMeshBuilder::createPrimitive( "Cube" );
            if ( mesh == nullptr )
                return nullptr;
            vector<float3> listPosition;
            vector<float3> listNormal;
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                for ( const MeshVertex& vertex : mesh->getCPUView().getVertices() )
                {
                    listPosition.push_back( float3{ vertex._arrPosition[0], vertex._arrPosition[1] + static_cast<float32>( frame ), vertex._arrPosition[2] } );
                    listNormal.push_back( vertex.getNormal() );
                }
            }
            shared_ptr<MeshVertexAnimation> animation = make_shared<MeshVertexAnimation>();
            animation->_frameCount                    = frameCount;
            animation->_vertexCount                   = mesh->getVertexCount();
            animation->_duration                      = Duration::fromSeconds( 1.0f );
            if ( animation->quantize( listPosition, listNormal ) == false )
                return nullptr;
            mesh->setVertexAnimation( animation );
            return mesh;
        }
    };
} // namespace sw::test
