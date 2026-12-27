/**
 * @file TestRHIMeshVertexStreams.cpp
 * @brief CPU 정점 → GPU 메시 정점 스트림 변환(`RHIMeshVertexStreams`) — 위치 구간 · 속성 구간 배치, snorm8 반올림 · 부호, 전체 정밀도 형식이 값을 그대로 두는지.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/PackedValues.h"

#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIMeshVertexStreams.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIMeshVertexStreams )

using namespace sw;

namespace
{
    MeshVertex makeVertex( float32 x, float32 normalY, float32 tangentW, float32 dataInTangent )
    {
        MeshVertex vertex{};
        vertex._positionArray[0] = x;
        vertex._positionArray[1] = 2.0f;
        vertex._positionArray[2] = 3.0f;
        vertex._normalArray[1]   = normalY;
        vertex._uvArray[0]       = 1024.5f; // 물은 월드 좌표를 UV 로 싣는다 — 줄이지 않는다
        vertex._colorArray[0]    = 16.0f;   // 지형은 색에 데이터를 싣는다 — 줄이지 않는다
        vertex._tangents[0]  = dataInTangent;
        vertex._tangents[3]  = tangentW;
        return vertex;
    }
} // namespace

SW_TEST_CASE( RHIMeshVertexStreamsTest, PackedSplitsPositionAndAttributes )
{
    const MeshVertex vertices[2] = { makeVertex( 1.0f, 1.0f, -1.0f, 0.5f ), makeVertex( 4.0f, -1.0f, 1.0f, 0.0f ) };
    const uint32     capacity     = 2;
    vector<uint8>    byteList( RHIMeshVertexStreams::computeBufferBytes( MeshVertexFormat::Packed, capacity ) );
    const uint32     attributeAt = RHIMeshVertexStreams::computeAttributeOffset( capacity );
    RHIMeshVertexStreams::write( MeshVertexFormat::Packed, &vertices[0], 1, 0, capacity, byteList.data() );
    RHIMeshVertexStreams::write( MeshVertexFormat::Packed, &vertices[1], 1, 1, capacity, byteList.data() ); // 자리를 받아 이어 쓴다(LOD 단계 · 풀의 메시)

    SW_EXPECT_EQUAL( 2u * ( 12u + 24u ), static_cast<uint32>( byteList.size() ) ); // 정점 색이 half 라 속성이 24 B(R-15)
    SW_EXPECT_EQUAL( 24u, attributeAt );
    const float32* pPosition = reinterpret_cast<const float32*>( byteList.data() );
    SW_EXPECT_NEAR( 4.0f, pPosition[3], 0.0f ); // 두 번째 정점의 x — 위치는 12 B 씩 붙어 있다
    const RHIPackedMeshAttributes* pAttributes = reinterpret_cast<const RHIPackedMeshAttributes*>( byteList.data() + attributeAt );
    SW_EXPECT_EQUAL( int8{ 127 }, pAttributes[0]._normalArray[1] );
    SW_EXPECT_EQUAL( int8{ -127 }, pAttributes[1]._normalArray[1] );
    SW_EXPECT_EQUAL( int8{ -127 }, pAttributes[0]._tangents[3] ); // 바이탄젠트 부호
    SW_EXPECT_EQUAL( int8{ 127 }, pAttributes[1]._tangents[3] );
    SW_EXPECT_NEAR( 1024.5f, pAttributes[0]._uvArray[0], 0.0f );
    SW_EXPECT_NEAR( 16.0f, pAttributes[0]._colorArray[0].toFloat(), 0.0f ); // half 가 정확히 담는 값(1 넘는 데이터 — 물의 깊이)
}

SW_TEST_CASE( RHIMeshVertexStreamsTest, PackedKeepsTheSeamMark )
{
    const MeshVertex vertices[2] = { makeVertex( 1.0f, 1.0f, MeshVertex::makeSeamTangentW( -1.0f, 5u ), 0.5f ), makeVertex( 4.0f, 1.0f, MeshVertex::makeSeamTangentW( 1.0f, MeshVertex::kSeamEdgeMaskAll ), 0.0f ) };
    vector<uint8>    byteList( RHIMeshVertexStreams::computeBufferBytes( MeshVertexFormat::Packed, 2 ) );
    RHIMeshVertexStreams::write( MeshVertexFormat::Packed, vertices, 2, 0, 2, byteList.data() );
    const RHIPackedMeshAttributes* pAttributes = reinterpret_cast<const RHIPackedMeshAttributes*>( byteList.data() + RHIMeshVertexStreams::computeAttributeOffset( 2 ) );
    SW_EXPECT_EQUAL( int8{ -6 }, pAttributes[0]._tangents[3] ); // 1 + 변 묶음 5
    SW_EXPECT_EQUAL( int8{ 64 }, pAttributes[1]._tangents[3] );
}

SW_TEST_CASE( RHIMeshVertexStreamsTest, FullKeepsDataCarriedInTangent )
{
    const MeshVertex vertex = makeVertex( 1.0f, 1.0f, 1.0f, 4096.0f ); // 지형 형태 변환이 탄젠트에 싣는 경계 좌표
    vector<uint8>    byteList( RHIMeshVertexStreams::computeBufferBytes( MeshVertexFormat::HighPrecision, 1 ) );
    RHIMeshVertexStreams::write( MeshVertexFormat::HighPrecision, &vertex, 1, 0, 1, byteList.data() );

    SW_EXPECT_EQUAL( 12u + 52u, static_cast<uint32>( byteList.size() ) );
    const RHIHighPrecisionMeshAttributes* pAttributes = reinterpret_cast<const RHIHighPrecisionMeshAttributes*>( byteList.data() + 12 );
    SW_EXPECT_NEAR( 4096.0f, pAttributes->_tangents[0], 0.0f );
    SW_EXPECT_NEAR( 1.0f, pAttributes->_normalArray[1], 0.0f );
    SW_EXPECT_NEAR( 16.0f, pAttributes->_colorArray[0], 0.0f );
}

SW_TEST_FILE_END()
