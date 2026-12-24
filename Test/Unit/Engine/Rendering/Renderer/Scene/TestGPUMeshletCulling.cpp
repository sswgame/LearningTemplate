// GPUMeshletCullingTest — meshlet 컬링이 맡는 배치의 인자 구간 · meshlet 공유 · 상한을 봅니다(nogpu).
#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUMeshletCulling.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGPUMeshletCulling )

using namespace sw;

/**
 * @brief [GPUMeshletCullingTest] 일마다 인자 구간은 개수 1 + 드로우 상한 + 스크래치(마스크 · 시작 자리)이고, 같은 meshlet 범위를 쓰는 배치는 한 벌을 나눠 쓴다
 * @details 변이: 공유를 시작 주소만으로 하면 같은 자리에서 시작하는 더 긴 범위가 뒤 메시의 meshlet 을 읽어 마지막 두 단언이 진다.
 */
SW_TEST_CASE( GPUMeshletCullingTest, JobsGetContiguousArgsAndShareMeshlets )
{
    const shadermath::GPUMeshlet arrMeshlet[5]{};
    GPUMeshletCulling            culling;
    SW_REQUIRE_TRUE( culling.tryAddJob( 3u, 10u, 0u, span<const shadermath::GPUMeshlet>( arrMeshlet, 3u ) ) );
    SW_REQUIRE_TRUE( culling.tryAddJob( 4u, 2u, 96u, span<const shadermath::GPUMeshlet>( arrMeshlet, 3u ) ) );
    SW_EXPECT_EQUAL( 0u, culling.getJobs()[0]._argsOffset );
    // 일 0: 개수 1 + 드로우 30 + 스크래치 8 바이트(원소 1). 일 1: 1 + 6 + 1.
    SW_EXPECT_EQUAL( 32u, culling.getJobs()[1]._argsOffset );
    SW_EXPECT_EQUAL( 40u, culling.getArgsCount() );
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

    // 일마다 66356 원소(개수 1 + 드로우 65535 + 스크래치 820)라 2^18 안에 세 번 든다.
    uint32 accepted = 0;
    while ( accepted < 8u && culling.tryAddJob( accepted, GPUMeshletCulling::kMaxDrawsPerBatch, 0u, one ) )
    {
        ++accepted;
    }
    SW_EXPECT_EQUAL( 3u, accepted );
    SW_EXPECT_EQUAL( 199068u, culling.getArgsCount() );
}

/** @brief [GPUMeshletCullingTest] 뷰 번호는 주 시점 0, 태양 슬롯 1.. 이고 나머지 슬롯은 meshlet 인자가 없다 */
SW_TEST_CASE( GPUMeshletCullingTest, ViewIndexCoversMainAndSunSlotsOnly )
{
    SW_EXPECT_EQUAL( 0u, GPUMeshletCulling::findViewIndex( 0u, 0u, 4u, 4u ).value_or( 99u ) );
    SW_EXPECT_EQUAL( 1u, GPUMeshletCulling::findViewIndex( 4u, 0u, 4u, 4u ).value_or( 99u ) );
    SW_EXPECT_EQUAL( 4u, GPUMeshletCulling::findViewIndex( 7u, 0u, 4u, 4u ).value_or( 99u ) );
    SW_EXPECT_FALSE( GPUMeshletCulling::findViewIndex( 8u, 0u, 4u, 4u ).has_value() );
    SW_EXPECT_FALSE( GPUMeshletCulling::findViewIndex( 1u, 0u, 4u, 4u ).has_value() );
    // 합친 그림자 칸이 점 · 스팟 타일과 함께 쓰이면 태양 슬롯 수가 0 이다.
    SW_EXPECT_FALSE( GPUMeshletCulling::findViewIndex( 1u, 0u, 1u, 0u ).has_value() );
}

/** @brief [GPUMeshletCullingTest] 원뿔 판정의 눈은 원근이면 눈 위치, 직교면 깊이가 늘어나는 방향이다 */
SW_TEST_CASE( GPUMeshletCullingTest, ConeViewFollowsTheProjection )
{
    const float3 eye{ 1.0f, 2.0f, 3.0f };

    float4x4 perspective{};
    perspective._34    = 1.0f;
    const float4 point = GPUMeshletCulling::makeConeView( perspective, eye );
    SW_EXPECT_EQUAL( 1.0f, point._w );
    SW_EXPECT_EQUAL( 2.0f, point._y );

    // 직교: 클립 w 열은 (0,0,0,1) 이고 클립 z 열이 아래(-y)를 본다.
    float4x4 ortho{};
    ortho._44              = 1.0f;
    ortho._13              = 0.0f;
    ortho._23              = -0.5f;
    ortho._33              = 0.0f;
    const float4 direction = GPUMeshletCulling::makeConeView( ortho, eye );
    SW_EXPECT_EQUAL( 2.0f, direction._w );
    SW_EXPECT_EQUAL( -1.0f, direction._y );
}

SW_TEST_FILE_END()
