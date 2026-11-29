// GPUVertexAnimationPoolTest — 정점 애니메이션 테이블 풀: 구간이 모자라 통째로 다시 둘 때는 옛 버퍼가 충분히 커도 새 버퍼에 올린다(가짜 디바이스, nogpu).
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshVertex.h"
#include "Engine/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Graphics/RHI/Tests/FakeRHIDevice.h"
#include "Engine/Renderer/Scene/GPUVertexAnimationPool.h"

using namespace sw;

namespace
{
    struct VertexAnimationPoolTestUtil
    {
        /** @brief 프레임 @p frameCount 개짜리 정점 애니메이션을 단 큐브입니다(원소 = 프레임 × 정점 24). */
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
                    listNormal.push_back( float3{ vertex._arrNormal[0], vertex._arrNormal[1], vertex._arrNormal[2] } );
                }
            }
            shared_ptr<MeshVertexAnimation> animation = make_shared<MeshVertexAnimation>();
            animation->_frameCount                    = frameCount;
            animation->_vertexCount                   = mesh->getVertexCount();
            animation->_duration                      = 1.0f;
            if ( animation->quantize( listPosition, listNormal ) == false )
                return nullptr;
            mesh->setVertexAnimation( animation );
            return mesh;
        }
    };
} // namespace

/**
 * @brief [GPUVertexAnimationPoolTest] 구간이 모자라 다시 둘 때는 새 용량이 옛 버퍼에 들어가도 새 버퍼를 만든다 — 펜스를 기다리던 반납 구간을 덮지 않는다
 * @details 메시 A(테이블 a 단어)를 둔 풀의 용량은 a × 1.5 + 1024 다. A 를 빼고 같은 크기의 B 를 넣으면 A 의 구간은 펜스 대기 중이라 남은 자리가 모자라 다시 둔다.
 *          그 새 용량은 옛 버퍼에 들어가므로 예전에는 옛 버퍼를 그대로 쓰고 0 번부터 B 를 올려, 앞 프레임이 아직 읽는 A 의 구간을 덮었다.
 */
SW_TEST_CASE( GPUVertexAnimationPoolTest, ReplacingAllocatesANewBufferEvenWhenItFits )
{
    test::FakeRHIBufferFactory factory;
    test::FakeRHIDevice        device;
    device._pResourceFactory = &factory;

    const shared_ptr<Mesh> first  = VertexAnimationPoolTestUtil::makeAnimatedCube( 100 ); // 원소 2400 — 테이블이 2048 단어를 넘어야 남은 자리가 모자란다
    const shared_ptr<Mesh> second = VertexAnimationPoolTestUtil::makeAnimatedCube( 100 );
    SW_REQUIRE_NOT_NULL( first.get() );
    SW_REQUIRE_NOT_NULL( second.get() );

    const RHIUploadPhase   phase = RHIUploadPhaseTestAccess::open( device );
    GPUVertexAnimationPool pool;
    pool.rebuild( phase, vector<Mesh*>{ first.get() } );
    SW_REQUIRE_TRUE( pool.getBaseOf( first.get() ) != GPUVertexAnimationPool::kInvalidBase );
    const RHIBufferHandle firstBuffer = pool.getBuffer()._buffer;
    const uint32          firstWords  = pool.getWordCount();
    SW_REQUIRE_TRUE( firstBuffer != RHIBufferHandle{ 0 } );

    pool.rebuild( phase, vector<Mesh*>{ second.get() } );
    SW_REQUIRE_TRUE( pool.getBaseOf( second.get() ) != GPUVertexAnimationPool::kInvalidBase );
    SW_EXPECT_TRUE( pool.getWordCount() <= firstWords ); // 새 용량이 옛 버퍼에 들어가는 경우다
    SW_EXPECT_TRUE( pool.getBuffer()._buffer != firstBuffer );

    pool.release( &device );
}
