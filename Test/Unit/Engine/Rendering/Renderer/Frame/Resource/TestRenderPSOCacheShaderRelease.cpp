/**
 * @file TestRenderPSOCacheShaderRelease.cpp
 * @brief 셰이더 핫 리로드가 그 셰이더를 쓰는 PSO 만 놓는가 — 패스 자원 · 다른 셰이더의 PSO 는 그대로다(`RenderPSOCache::releasePSOsUsingShader`).
 * @details 디바이스는 가짜(`test::FakeRHIDevice`)이고 팩토리(`test::FakeRHIDevice`)가 파괴한 PSO 를 적는다. desc 는 레이아웃 없이 적는다(`registerDesc` — 리플렉션이 필요 없다).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Duration.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Base/FrameTimeBudget.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOBuilder.h"

SW_TEST_FILE_BEGIN( TestRenderPSOCacheShaderRelease )

using namespace sw;

namespace
{
    RHIPipelineStateDesc makeGraphicsDesc( const utf8* pShaderPath )
    {
        RHIPipelineStateDesc desc{};
        desc._vertexShaderPath = pShaderPath;
        desc._pixelShaderPath  = pShaderPath;
        return desc;
    }

    /** @brief 핸들 @p handle 을 소유한 PSO 입니다(만들지 않고 값만 넣는다). */
    RHIPipelineState makePSO( RHIPipelineStateHandle handle )
    {
        RHIPipelineState pso;
        pso._handle = handle;
        return pso;
    }

    /** @brief 서로 다른 변형 키입니다(퍼뮤테이션 해시만 다르다). */
    MaterialPSOKey makeVariantKey( uint64 permutationHash )
    {
        MaterialPSOKey key{};
        key._passPSO         = RHIPipelineStateHandle{ 1 };
        key._permutationHash = permutationHash;
        return key;
    }

    /** @brief 미리 만들기 1 · 급한 2 · 미리 만들기 3 · 급한 4 를 부른 스레드 길로 넣습니다(퍼뮤테이션 해시가 넣은 번호다). */
    void submitUrgentAndLowJobs(MaterialPSOBuilder& builder, IRHIDevice& device )
    {
        const Priority arrPriority[] = { Priority::Low, Priority::High, Priority::Low, Priority::High };
        for ( uint64 index = 0; index < SW_COUNT_OF( arrPriority ); ++index )
        {
            builder.submit( &device, MaterialPSOBuilder::Job{ makeVariantKey( index + 1 ), makeGraphicsDesc( "shaders/forward.hlsl" ) }, arrPriority[index], TaskExecutionThread::CallingThread );
        }
    }

    /** @brief 결과의 퍼뮤테이션 해시를 차례대로 덧붙입니다. 실패 결과라 레이아웃이 없어야 합니다. */
    void appendResultOrder( MaterialPSOBuilder& builder, vector<uint64>& inOutListOrder )
    {
        vector<MaterialPSOBuilder::Result> listResult;
        builder.takeResults( listResult );
        for ( const MaterialPSOBuilder::Result& result : listResult )
        {
            SW_EXPECT_TRUE( result._pLayout == nullptr );
            inOutListOrder.push_back( result._key._permutationHash );
        }
    }
} // namespace

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 바뀐 셰이더의 PSO 만 파괴하고, 패스 PSO 를 놓으면 그 패스에서 나온 머티리얼 변형도 놓는다
 * @details 변이: 빈 경로를 일치로 보면(컴퓨트 desc 의 빈 정점 경로) 첫 놓기에서 엔진 PSO 둘이 함께 사라져 첫 단언 묶음이 진다.
 *          패스 PSO 를 놓을 때 변형을 남기면 변형 PSO(4)가 파괴되지 않아 둘째 묶음이 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, ReleasesOnlyPSOsOfTheChangedShader )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kForwardPSO{ 1 };
    const RHIPipelineStateHandle kShadowPSO{ 2 };
    const RHIPipelineStateHandle kBlurPSO{ 3 };
    const RHIPipelineStateHandle kVariantPSO{ 4 };

    RenderPSOCache cache;
    cache.registerDesc( kForwardPSO, makeGraphicsDesc( "shaders/forward.hlsl" ) );
    cache.setEnginePSO( &device, RenderPassKind::ForwardOpaque, makePSO( kForwardPSO ) );
    cache.registerDesc( kShadowPSO, makeGraphicsDesc( "shaders/shadow.hlsl" ) );
    cache.setEnginePSO( &device, RenderPassKind::Shadow, makePSO( kShadowPSO ) );
    RHIPipelineStateDesc computeDesc{};
    computeDesc._computeShaderPath = "shaders/blur_cs.hlsl";
    cache.registerDesc( kBlurPSO, computeDesc );
    const hashed_string computePassName{ "Blur" };
    cache.setPipelineComputePSO( &device, computePassName, makePSO( kBlurPSO ), ComputeShaderBindings{} );
    // 머티리얼 변형: 만든 것(4 — 그림자 셰이더) · 실패한 것 · 만드는 중인 것.
    cache.registerDesc( kVariantPSO, makeGraphicsDesc( "shaders/shadow.hlsl" ) );
    cache.setMaterialPSO( makeVariantKey( 100 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kVariantPSO ) ) );
    cache.setMaterialPSO( makeVariantKey( 101 ), RenderPSOCache::MaterialPSOEntry::makeFailed() );
    cache.setMaterialPSO( makeVariantKey( 102 ), RenderPSOCache::MaterialPSOEntry::makeBuilding() );

    // 컴퓨트 셰이더 하나 — 그 PSO 만 놓고, 실패한 변형 · 만드는 중인 변형은 다시 만들게 지운다. 패스 PSO · 만든 변형은 그대로다.
    SW_EXPECT_EQUAL( 1u, cache.releasePSOsUsingShader( &device, "engine:shaders/blur_cs.hlsl" ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kBlurPSO } );
    ComputePipeline found{};
    SW_EXPECT_FALSE( cache.findPipelineComputePSO( computePassName, found ) );
    SW_EXPECT_EQUAL( kForwardPSO, cache.findEnginePSO( RenderPassKind::ForwardOpaque ) );
    SW_EXPECT_EQUAL( kShadowPSO, cache.findEnginePSO( RenderPassKind::Shadow ) );
    SW_EXPECT_EQUAL( kVariantPSO, cache.findMaterialPSO( makeVariantKey( 100 ) )._pso );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 101 ) )._state == RenderPSOCache::MaterialPSOState::Absent );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 102 ) )._state == RenderPSOCache::MaterialPSOState::Absent );

    // 포워드 셰이더 — 그 패스 PSO 를 놓고, 변형 키에 패스 PSO 핸들이 들어 있으니 만든 변형도 놓는다. 그림자 패스 PSO 는 그대로다.
    device._listDestroyedPipelineState.clear();
    SW_EXPECT_EQUAL( 2u, cache.releasePSOsUsingShader( &device, "shaders/forward.hlsl" ) );
    SW_EXPECT_TRUE( VectorUtil::contains( device._listDestroyedPipelineState, kForwardPSO ) );
    SW_EXPECT_TRUE( VectorUtil::contains( device._listDestroyedPipelineState, kVariantPSO ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.findEnginePSO( RenderPassKind::ForwardOpaque ) );
    SW_EXPECT_EQUAL( kShadowPSO, cache.findEnginePSO( RenderPassKind::Shadow ) );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 100 ) )._state == RenderPSOCache::MaterialPSOState::Absent );
    RHIPipelineStateDesc desc{};
    SW_EXPECT_FALSE( cache.findDesc( kForwardPSO, desc ) );
    SW_EXPECT_TRUE( cache.findDesc( kShadowPSO, desc ) );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 파이프라인 그래픽스 패스 PSO 는 패스 이름이 열쇠다 — 같은 종류의 두 패스가 PSO 를 따로 가지고, 셰이더를 놓으면 그 패스 PSO 와 그 위의 변형만 놓는다
 * @details 변이: 패스 PSO 를 놓을 때 변형을 남기면 변형(23)이 파괴 목록에 없어 진다. 열쇠가 종류면 둘째 이름이 첫째를 덮어 21 이 첫 파괴 목록에 들어 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, PipelinePassPSOsAreKeyedByPassName )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kCascadePSO{ 21 };
    const RHIPipelineStateHandle kLocalPSO{ 22 };
    const RHIPipelineStateHandle kVariantPSO{ 23 };
    const hashed_string          cascadeName{ "Shadow" };
    const hashed_string          localName{ "LocalShadow" };
    RenderPSOCache               cache;
    cache.registerDesc( kCascadePSO, makeGraphicsDesc( "shaders/shadow.hlsl" ) );
    cache.setPipelinePassPSO( &device, cascadeName, makePSO( kCascadePSO ) );
    cache.registerDesc( kLocalPSO, makeGraphicsDesc( "shaders/local_shadow.hlsl" ) );
    cache.setPipelinePassPSO( &device, localName, makePSO( kLocalPSO ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    RHIPipelineStateHandle found{ 0 };
    SW_REQUIRE_TRUE( cache.findPipelinePassPSO( cascadeName, found ) );
    SW_EXPECT_EQUAL( kCascadePSO, found );
    SW_REQUIRE_TRUE( cache.findPipelinePassPSO( localName, found ) );
    SW_EXPECT_EQUAL( kLocalPSO, found );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, cache.findEnginePSO( RenderPassKind::Shadow ) ); // 종류 칸과 섞이지 않는다

    MaterialPSOKey variantKey{};
    variantKey._passPSO         = kLocalPSO;
    variantKey._permutationHash = 7;
    cache.registerDesc( kVariantPSO, makeGraphicsDesc( "shaders/material.hlsl" ) );
    cache.setMaterialPSO( variantKey, RenderPSOCache::MaterialPSOEntry::ready( makePSO( kVariantPSO ) ) );
    SW_EXPECT_EQUAL( 2u, cache.releasePSOsUsingShader( &device, "shaders/local_shadow.hlsl" ) );
    SW_EXPECT_TRUE( VectorUtil::contains( device._listDestroyedPipelineState, kLocalPSO ) );
    SW_EXPECT_TRUE( VectorUtil::contains( device._listDestroyedPipelineState, kVariantPSO ) );
    SW_EXPECT_FALSE( VectorUtil::contains( device._listDestroyedPipelineState, kCascadePSO ) );
    SW_EXPECT_FALSE( cache.findPipelinePassPSO( localName, found ) );
    SW_EXPECT_TRUE( cache.findPipelinePassPSO( cascadeName, found ) );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 엔진 · 출력 · 모듈 PSO 를 덮어쓰면 옛 핸들을 장치의 해제 진입점으로 놓는다
 * @details 변이: 덮어쓰기가 옛 핸들을 잊기만 하면(예전) 파괴 목록이 비어 진다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, OverwriteReleasesThePreviousPSO )
{
    test::FakeRHIDevice device;

    const RHIPipelineStateHandle kOld{ 11 };
    const RHIPipelineStateHandle kNew{ 12 };
    constexpr uint64             kProgramDescHash = 0x5052'4F47ull; // 서술체 지문 하나(값은 무엇이든 같은 키)
    RenderPSOCache               cache;
    cache.setEnginePSO( &device, RenderPassKind::Shadow, makePSO( kOld ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState.empty() );
    cache.setEnginePSO( &device, RenderPassKind::Shadow, makePSO( kNew ) );
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == vector<RHIPipelineStateHandle>{ kOld } );
    SW_EXPECT_EQUAL( kNew, cache.findEnginePSO( RenderPassKind::Shadow ) );

    device._listDestroyedPipelineState.clear();
    cache.setOutputPSO( &device, RenderPassKind::Present, RHIFormat::R8G8B8A8_UNORM, makePSO( kOld ) );
    cache.setOutputPSO( &device, RenderPassKind::Present, RHIFormat::R8G8B8A8_UNORM, makePSO( kNew ) );
    cache.setGlobalPSO( &device, kProgramDescHash, makePSO( kOld ) );
    cache.setGlobalPSO( &device, kProgramDescHash, makePSO( RHIPipelineStateHandle{} ) ); // 실패(0)로 덮어도 옛 핸들은 놓는다
    SW_EXPECT_TRUE( device._listDestroyedPipelineState == ( vector<RHIPipelineStateHandle>{ kOld, kOld } ) );
}

/**
 * @brief [RenderPSOCacheTest] 변형 키는 축마다 값으로 견준다 — 축 하나만 달라도 다른 변형이다
 * @details 변이: 비교에서 축 하나(보기 모드 · 정점 형식 · 컬 반전)를 빼면 그 축의 단언이 진다.
 */
SW_TEST_CASE( RenderPSOCacheTest, MaterialVariantKeyComparesEveryAxis )
{
    RenderPSOCache cache;
    SW_EXPECT_TRUE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
    SW_EXPECT_FALSE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
    MaterialPSOKey viewMode  = makeVariantKey( 7 );
    viewMode._viewMode       = RenderViewMode::Wireframe;
    MaterialPSOKey vertex    = makeVariantKey( 7 );
    vertex._vertexFormat     = MeshVertexFormat::HighPrecision;
    MaterialPSOKey culling   = makeVariantKey( 7 );
    culling._bReverseCulling = SW_TRUE;
    MaterialPSOKey passPSO   = makeVariantKey( 7 );
    passPSO._passPSO         = RHIPipelineStateHandle{ 2 };
    SW_EXPECT_TRUE( cache.beginMaterialPSO( viewMode ) );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( vertex ) );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( culling ) );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( passPSO ) );
    for ( const MaterialPSOKey& key : { makeVariantKey( 7 ), viewMode, vertex, culling, passPSO } )
    {
        SW_EXPECT_TRUE( cache.findMaterialPSO( key )._state == RenderPSOCache::MaterialPSOState::Building );
    }
}

/**
 * @brief [RenderPSOCacheTest] 핸들과 상태를 함께 묻는 조회는 준비된 변형만 핸들로 내고 상태는 항상 돌려준다
 * @details 변이: 만드는 중 · 실패 항목의 핸들을 그대로 내면 셋째 · 다섯째 단언이 진다. 상태를 쓰지 않으면 상태 단언이 진다.
 */
SW_TEST_CASE( RenderPSOCacheTest, FindMaterialPSOReturnsHandleAndStateInOneLookup )
{
    const RHIPipelineStateHandle kReadyPSO{ 9 };
    RenderPSOCache               cache;
    cache.setMaterialPSO( makeVariantKey( 3 ), RenderPSOCache::MaterialPSOEntry::ready( makePSO( kReadyPSO ) ) );
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( makeVariantKey( 2 ) ) );
    cache.setMaterialPSO( makeVariantKey( 4 ), RenderPSOCache::MaterialPSOEntry::makeFailed() );

    const RenderPSOCache::MaterialPSOLookup absent = cache.findMaterialPSO( makeVariantKey( 1 ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, absent._pso );
    SW_EXPECT_TRUE( absent._state == RenderPSOCache::MaterialPSOState::Absent );
    const RenderPSOCache::MaterialPSOLookup building = cache.findMaterialPSO( makeVariantKey( 2 ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, building._pso );
    SW_EXPECT_TRUE( building._state == RenderPSOCache::MaterialPSOState::Building );
    const RenderPSOCache::MaterialPSOLookup ready = cache.findMaterialPSO( makeVariantKey( 3 ) );
    SW_EXPECT_EQUAL( kReadyPSO, ready._pso );
    SW_EXPECT_TRUE( ready._state == RenderPSOCache::MaterialPSOState::Ready );
    const RenderPSOCache::MaterialPSOLookup failed = cache.findMaterialPSO( makeVariantKey( 4 ) );
    SW_EXPECT_EQUAL( RHIPipelineStateHandle{}, failed._pso );
    SW_EXPECT_TRUE( failed._state == RenderPSOCache::MaterialPSOState::Failed );
}

/**
 * @brief [RenderPSOCacheShaderReleaseTest] 핫 리로드 앞에 넣은 변형 생성은 받지 않는다 — 줄은 비고, 그 키는 새로 시작할 수 있다
 * @details 변이: 만드는 중인 변형을 남기면(예전) 옛 바이트코드로 만든 PSO 가 그 키의 답이 되고, 패스 PSO 를 놓은 뒤에는 찾는 쪽 없는 옛 키 항목이 쌓인다.
 */
SW_TEST_CASE( RenderPSOCacheShaderReleaseTest, DiscardsVariantsQueuedBeforeReload )
{
    test::FakeRHIDevice device;

    RenderPSOCache cache;
    SW_REQUIRE_TRUE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
    cache.requestMaterialPSO( &device, makeVariantKey( 7 ), makeGraphicsDesc( "shaders/forward.hlsl" ), Priority::High, TaskExecutionThread::CallingThread ); // 줄에만 있다(부른 스레드가 만드는 길)
    SW_EXPECT_EQUAL( 1u, cache.getPendingMaterialPSOBuilds() );
    SW_EXPECT_EQUAL( 0u, cache.releasePSOsUsingShader( &device, "shaders/forward.hlsl" ) );
    SW_EXPECT_EQUAL( 0u, cache.getPendingMaterialPSOBuilds() );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 7 ) )._state == RenderPSOCache::MaterialPSOState::Absent );
    SW_EXPECT_EQUAL( 0u, cache.pollMaterialPSOBuilds( &device, TaskExecutionThread::CallingThread, 0u ) );
    SW_EXPECT_TRUE( cache.findMaterialPSO( makeVariantKey( 7 ) )._state == RenderPSOCache::MaterialPSOState::Absent );
    SW_EXPECT_TRUE( cache.beginMaterialPSO( makeVariantKey( 7 ) ) );
}

/**
 * @brief [RenderPSOCacheTest] 부른 스레드의 생성은 급한 줄 → 미리 만들기 줄의 넣은 차례로 결과를 낸다 — 예산이 없어 한 번에 꺼내도, 예산으로 여러 번에 나눠도 같다
 * @details 가짜 장치는 앞단을 묶지 않아 생성이 실패 결과로 끝난다(차례만 본다). 변이: 한 번에 꺼낼 때 미리 만들기 줄을 먼저 옮기면 첫 묶음이 진다.
 *          만드는 중 수를 덜 빼면 남은 수 단언이 진다. 작업 풀이 없는 테스트라 레이아웃 구간은 직렬로 돈다(병렬 차례는 이 테스트가 보지 않는다).
 */
SW_TEST_CASE( RenderPSOCacheTest, CallerBuildKeepsUrgentThenLowSubmitOrder )
{
    SW_EXPECT_LOG( "RHI.PipelineFrontUnbound" );
    test::FakeRHIDevice      device;
    ShaderBindingLayoutCache layoutCache;
    MaterialPSOBuilder       builder{ layoutCache };
    const vector<uint64>     listExpected{ 2, 4, 1, 3 };

    submitUrgentAndLowJobs( builder, device );
    FrameTimeBudget unlimited{};
    SW_EXPECT_EQUAL( 4u, builder.buildOnCaller( unlimited ) );
    SW_EXPECT_EQUAL( 0u, builder.getPendingCount() );
    vector<uint64> listOrder;
    appendResultOrder( builder, listOrder );
    SW_EXPECT_TRUE( listOrder == listExpected );

    // 1 us 예산은 부를 때마다 하나 이상 만들고 끊긴다 — 몇 개씩 끊기든 모은 차례는 같아야 한다.
    submitUrgentAndLowJobs( builder, device );
    listOrder.clear();
    for ( uint32 call = 0; call < listExpected.size() && builder.getPendingCount() > 0; ++call )
    {
        FrameTimeBudget budget = FrameTimeBudget::fromMicroseconds( 1 );
        SW_EXPECT_TRUE( builder.buildOnCaller( budget ) > 0u );
        appendResultOrder( builder, listOrder );
    }
    SW_EXPECT_EQUAL( 0u, builder.getPendingCount() );
    SW_EXPECT_TRUE( listOrder == listExpected );
}

SW_TEST_FILE_END()
