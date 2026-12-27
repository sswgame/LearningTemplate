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

SW_TEST_FILE_END()
