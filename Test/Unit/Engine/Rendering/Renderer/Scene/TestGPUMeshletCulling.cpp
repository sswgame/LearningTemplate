// GPUMeshletCullingTest — meshlet 컬링이 맡는 배치의 인자 구간 · meshlet 공유 · 상한을 봅니다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUMeshletCulling.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGPUMeshletCulling )

using namespace sw;

/**
 * @brief [GPUMeshletCullingTest] 일마다 인자 구간은 개수 1 + 드로우 상한이고, 같은 meshlet 범위를 쓰는 배치는 한 벌을 나눠 쓴다
 * @details 변이: 공유를 시작 주소만으로 하면 같은 자리에서 시작하는 더 긴 범위가 뒤 메시의 meshlet 을 읽어 마지막 두 단언이 진다.
 */
SW_TEST_CASE( GPUMeshletCullingTest, JobsGetContiguousArgsAndShareMeshlets )
{
    const shadermath::GPUMeshlet arrMeshlet[5]{};
    GPUMeshletCulling            culling;
    SW_REQUIRE_TRUE( culling.tryAddJob( 3u, 10u, 0u, span<const shadermath::GPUMeshlet>( arrMeshlet, 3u ) ) );
    SW_REQUIRE_TRUE( culling.tryAddJob( 4u, 2u, 96u, span<const shadermath::GPUMeshlet>( arrMeshlet, 3u ) ) );
    SW_EXPECT_EQUAL( 0u, culling.getJobs()[0]._argsOffset );
    SW_EXPECT_EQUAL( 31u, culling.getJobs()[1]._argsOffset );
    SW_EXPECT_EQUAL( 38u, culling.getArgsCount() );
    SW_EXPECT_EQUAL( 0u, culling.getJobs()[1]._meshletBase );
    SW_EXPECT_EQUAL( size_t{ 3 }, culling.getMeshlets().size() );

    SW_REQUIRE_TRUE( culling.tryAddJob( 5u, 1u, 0u, span<const shadermath::GPUMeshlet>( arrMeshlet, 5u ) ) );
    SW_EXPECT_EQUAL( 3u, culling.getJobs()[2]._meshletBase );
    SW_EXPECT_EQUAL( size_t{ 8 }, culling.getMeshlets().size() );

    culling.clear();
    SW_EXPECT_EQUAL( 0u, culling.getArgsCount() );
    SW_EXPECT_TRUE( culling.getJobs().empty() );
}

/** @brief [GPUMeshletCullingTest] 배치 상한 · 전체 상한을 넘거나 그릴 것이 없으면 받지 않는다(그 배치는 배치 단위 인자로 그린다) */
SW_TEST_CASE( GPUMeshletCullingTest, RejectsBatchesOverTheDrawLimits )
{
    const shadermath::GPUMeshlet                 arrMeshlet[2]{};
    const span<const shadermath::GPUMeshlet>     one( arrMeshlet, 1u );
    GPUMeshletCulling                            culling;
    SW_EXPECT_FALSE( culling.tryAddJob( 0u, 0u, 0u, one ) );
    SW_EXPECT_FALSE( culling.tryAddJob( 0u, 1u, 0u, span<const shadermath::GPUMeshlet>() ) );
    SW_EXPECT_FALSE( culling.tryAddJob( 0u, GPUMeshletCulling::kMaxDrawsPerBatch, 0u, span<const shadermath::GPUMeshlet>( arrMeshlet, 2u ) ) );

    // 일마다 65536 칸(개수 1 + 드로우 65535)이라 2^18 안에 네 번 든다.
    uint32 accepted = 0;
    while ( accepted < 8u && culling.tryAddJob( accepted, GPUMeshletCulling::kMaxDrawsPerBatch, 0u, one ) )
    {
        ++accepted;
    }
    SW_EXPECT_EQUAL( 4u, accepted );
    SW_EXPECT_EQUAL( GPUMeshletCulling::kMaxDraws, culling.getArgsCount() );
}

SW_TEST_FILE_END()
