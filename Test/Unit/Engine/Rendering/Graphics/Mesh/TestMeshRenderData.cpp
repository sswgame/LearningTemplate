// MeshRenderDataTest — 메시의 GPU 버퍼(렌더 프록시 `MeshRenderData`)가 메시 수명에 묶여 디바이스 수명 통보를 받는지. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestMeshRenderData )

namespace
{
    /** @brief 정점 버퍼는 만들고 인덱스 버퍼는 만들지 못하는 장치입니다(메모리가 바닥난 백엔드). */
    class IndexFailingDevice final : public sw::test::FakeRHIDevice
    {
    protected:
        sw::RHIBufferHandle createBufferNative( const sw::RHIBufferDesc& desc ) override
        {
            return desc._type == sw::RHIBufferType::Index ? sw::RHIBufferHandle{ 0 } : sw::test::FakeRHIDevice::createBufferNative( desc );
        }
    };

    /** @brief @p _failAt 번째(1 부터) 정점 버퍼를 만들지 못하는 장치입니다. 스킨 메시는 레스트 · 가중치 · 정점 차례로 만든다. */
    class VertexFailingDevice final : public sw::test::FakeRHIDevice
    {
    public:
        uint32 _failAt{ 0 };
        uint32 _vertexCreateCount{ 0 };

    protected:
        sw::RHIBufferHandle createBufferNative( const sw::RHIBufferDesc& desc ) override
        {
            if ( desc._type == sw::RHIBufferType::Vertex && ++_vertexCreateCount == _failAt )
                return sw::RHIBufferHandle{ 0 };
            return sw::test::FakeRHIDevice::createBufferNative( desc );
        }
    };
} // namespace

/**
 * @brief [MeshRenderDataTest] 메시가 태어날 때 프록시가 통보 목록에 들고, 메시가 사라지면 함께 빠지는지 — 에셋 해제 ↔ GPU 자원 해제가 한 수명인지 검증
 */
SW_TEST_CASE( MeshRenderDataTest, ProxyLivesAndDiesWithTheMesh )
{
    const uint32             before = sw::RHIRenderResource::getRegisteredCount();
    sw::shared_ptr<sw::Mesh> mesh   = sw::Mesh::create( sw::MeshCPUAccess::Keep );
    SW_EXPECT_EQUAL( before + 1u, sw::RHIRenderResource::getRegisteredCount() );
    sw::MeshRenderData* pRenderData = &mesh->getRenderData();
    SW_EXPECT_FALSE( pRenderData->isRHIValid() );

    // 내용을 바꿔도(핫 리로드 · 지형 LOD 교체) 프록시는 그대로이고 버퍼만 놓인다 — 다음 initRHI 가 새 내용을 올린다.
    SW_REQUIRE_TRUE( mesh->setGeometry( sw::vector<sw::MeshVertex>( 3 ), sw::vector<uint32>{ 0, 1, 2 } ) );
    SW_EXPECT_TRUE( pRenderData == &mesh->getRenderData() );
    SW_EXPECT_FALSE( pRenderData->isRHIValid() );

    // 인덱스 버퍼를 만들지 못하면 올리지 못하고, 먼저 만든 정점 버퍼도 장치에 돌려준다(핸들이 남지 않는다).
    IndexFailingDevice failing;
    SW_EXPECT_LOG( "Mesh.CreateVertexBufferFailedVerts" );
    SW_EXPECT_FALSE( pRenderData->initRHI( &failing ) );
    SW_EXPECT_FALSE( pRenderData->isRHIValid() );
    SW_EXPECT_EQUAL( size_t{ 1 }, failing._listDestroyedBuffer.size() ); // 렌더 스레드가 없으니 놓기가 바로 백엔드 파괴까지 간다
    SW_EXPECT_TRUE( failing._uniqueLiveBuffer.empty() );

    // 만들 수 있는 장치에는 올라가고, 놓으면 다시 비어 있다.
    sw::test::FakeRHIDevice device;
    SW_EXPECT_TRUE( pRenderData->initRHI( &device ) );
    SW_EXPECT_TRUE( pRenderData->isRHIValid() );
    pRenderData->releaseRHI( &device );
    SW_EXPECT_FALSE( pRenderData->isRHIValid() );

    mesh.reset();
    SW_EXPECT_EQUAL( before, sw::RHIRenderResource::getRegisteredCount() );
}

/**
 * @brief [MeshRenderDataTest] 스킨 메시의 프록시는 레스트 · 가중치 버퍼도 함께 만들고 놓으며, 스킨 · 모프를 바꾸면 옛 내용의 버퍼를 놓는다
 * @details 셋(레스트 · 가중치 · 정점) 가운데 무엇을 못 만들어도 올리지 않고 먼저 만든 핸들은 장치에 돌아간다.
 *          변이: `setSkin` · `setMorphTargets` 가 버퍼를 놓지 않으면 스키닝 풀이 옛 가중치 · 차이를 복사한다.
 */
SW_TEST_CASE( MeshRenderDataTest, SkinSourceBuffersFollowTheProxy )
{
    const sw::shared_ptr<sw::Mesh> mesh = sw::Mesh::create( sw::MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometry( sw::vector<sw::MeshVertex>( 3 ), sw::vector<uint32>{ 0, 1, 2 } ) );
    sw::MeshRenderData&     renderData = mesh->getRenderData();
    sw::test::FakeRHIDevice device;
    SW_REQUIRE_TRUE( renderData.initRHI( &device ) );
    SW_EXPECT_TRUE( renderData.getSkinRestBuffer() == nullptr ); // 스킨이 없으면 만들지 않는다

    SW_REQUIRE_TRUE( mesh->setSkin( sw::vector<sw::MeshSkinVertex>( 3 ), sw::MeshSkinBinding::makeIdentity( 2u ) ) );
    SW_EXPECT_FALSE( renderData.isRHIValid() );
    SW_REQUIRE_TRUE( renderData.initRHI( &device ) );
    SW_EXPECT_TRUE( renderData.getSkinRestBuffer() != nullptr );
    SW_EXPECT_TRUE( renderData.getSkinWeightBuffer() != nullptr );

    SW_REQUIRE_TRUE( mesh->setMorphTargets( sw::vector<sw::MeshMorphTarget>( 1 ) ) );
    SW_EXPECT_FALSE( renderData.isRHIValid() );
    SW_EXPECT_TRUE( renderData.getSkinRestBuffer() == nullptr );
    SW_EXPECT_TRUE( device._uniqueLiveBuffer.empty() );

    SW_EXPECT_LOG( "Mesh.CreateSkinBufferFailed" );
    SW_EXPECT_LOG( "Mesh.CreateVertexBufferFailedVerts" );
    for ( const uint32 failAt : { 1u, 2u, 3u } )
    {
        VertexFailingDevice failing;
        failing._failAt = failAt;
        SW_EXPECT_FALSE( renderData.initRHI( &failing ) );
        SW_EXPECT_TRUE( renderData.getSkinRestBuffer() == nullptr );
        SW_EXPECT_TRUE( renderData.getSkinWeightBuffer() == nullptr );
        SW_EXPECT_TRUE( failing._uniqueLiveBuffer.empty() );
    }
}

SW_TEST_FILE_END()
