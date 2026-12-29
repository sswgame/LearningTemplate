/**
 * @file TestRHIRecordingBindings.cpp
 * @brief 공용 커맨드 컨텍스트가 지키는 바인딩 규약(뷰포트의 가위 · PSO 의 슬롯 비움 · 루트 상수 넘침 · 슬롯 범위) 테스트 — 다섯 백엔드가 같은 코드를 지난다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHITextureParameter.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHISurfaceTransform.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestRHIRecordingBindings )

using namespace sw;

namespace
{
    /** @brief 백버퍼 컬러 타깃 하나의 패스입니다. */
    RHIRenderPassBeginInfo makeBackBufferPass()
    {
        return RHIRenderPassBeginInfo::backBuffer( nullptr, RHIRenderPassLoadOp::Clear );
    }

    /** @brief 마지막으로 낸 뒤 바뀐 칸들입니다(칸 번호, 번호 — 뗀 칸은 무효). */
    vector<pair<uint32, RHIDescriptorIndex>> takeChanges( RHIShaderSlots& slots, RHIShaderSlotType type )
    {
        vector<pair<uint32, RHIDescriptorIndex>> listChange;
        slots.flush( type, [&listChange]( uint32 slot, RHIDescriptorIndex index )
        { listChange.emplace_back( slot, index ); } );
        return listChange;
    }
} // namespace

/** @brief [RHIRecordingBindingsTest] 뷰포트를 걸면 가위가 그 뷰포트로 돌아가고 새 패스는 패스 전체다. 변이: `setViewport` 가 가위를 다시 걸지 않으면 앞 가위가 남아 진다(WebGPU 가 그랬다). */
SW_TEST_CASE( RHIRecordingBindingsTest, ViewportResetsTheScissor )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    context.beginRenderPass( makeBackBufferPass() );
    SW_EXPECT_EQUAL( 64u, context._scissor._width );
    SW_EXPECT_EQUAL( 32u, context._scissor._height );
    context.setScissorRect( RHIScissorRect{ 8, 8, 4, 4 } );
    SW_EXPECT_EQUAL( 4u, context._scissor._width );

    context.setViewport( RHIViewport{ 16.0f, 4.0f, 32.0f, 16.0f } );
    SW_EXPECT_EQUAL( 16u, context._scissor._x );
    SW_EXPECT_EQUAL( 4u, context._scissor._y );
    SW_EXPECT_EQUAL( 32u, context._scissor._width );
    SW_EXPECT_EQUAL( 16u, context._scissor._height );

    context.setScissorRect( RHIScissorRect{ 60, 30, 100, 100 } ); // 패스 밖은 자른다
    SW_EXPECT_EQUAL( 4u, context._scissor._width );
    SW_EXPECT_EQUAL( 2u, context._scissor._height );

    context.endRenderPass();
    context.beginRenderPass( makeBackBufferPass() );
    SW_EXPECT_EQUAL( 0u, context._scissor._x );
    SW_EXPECT_EQUAL( 64u, context._scissor._width );
    SW_EXPECT_EQUAL( 64.0f, context._viewport._width );
}

/** @brief [RHIRecordingBindingsTest] 미리 돌린 화면의 논리 가위는 mapLogicalRect 결과로 명령 목록에 닿는다(64x32 이미지 = 논리 32x64 를 시계 방향 90 도). */
SW_TEST_CASE( RHIRecordingBindingsTest, LogicalScissorReachesTheContextMapped )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    context.beginRenderPass( makeBackBufferPass() );
    const RHISurfaceRotation rotation{
        RHISurfaceTransform::Rotate90, RHILogicalExtent{ 32, 64 }
    };
    context.setScissorRect( rotation.mapLogicalRect( RHILogicalRect{ 0, 0, 8, 4 } ) );
    SW_EXPECT_EQUAL( 60u, context._scissor._x );
    SW_EXPECT_EQUAL( 0u, context._scissor._y );
    SW_EXPECT_EQUAL( 4u, context._scissor._width );
    SW_EXPECT_EQUAL( 8u, context._scissor._height );
    context.endRenderPass();
}

/** @brief [RHIRecordingBindingsTest] 서술이 타깃보다 크거나 비어 있어도 패스는 타깃 안이다. */
SW_TEST_CASE( RHIRecordingBindingsTest, PassExtentStaysInsideTheTarget )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    context.beginRenderPass( makeBackBufferPass().setExtent( RHIPhysicalExtent{ 40, 400 } ) );
    SW_EXPECT_EQUAL( 40.0f, context._viewport._width );
    SW_EXPECT_EQUAL( 32.0f, context._viewport._height );
}

/** @brief [RHIRecordingBindingsTest] 다른 그래픽스 PSO 를 걸면 셰이더 슬롯 · 정점 슬롯이 비고(백엔드가 뗄 칸으로 온다), 같은 PSO 는 그대로 둔다. 변이: 비우기를 빼면 앞 PSO 의 번호가 남아 진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, AnotherPipelineClearsTheSlots )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    RHIShaderSlots&             slots = context.getBindings().getSlots( RHIBindPoint::Graphics );

    context.beginRenderPass( makeBackBufferPass() );
    context.setPipelineState( RHIPipelineStateHandle{ 10 } );
    context.bindStructuredBuffer( RHIBufferSRVIndex{ 7 }, 4 );
    (void)context.bindTextureParameter( RHITextureParameter::makeMaterialSlot( 0 ), RHITextureSRVIndex{ 9 } );
    context.bindConstantBuffer( RHIBufferSRVIndex{ 3 }, 0 );
    context.setVertexBuffer( 0, RHIBufferHandle{ 5 }, 12, 0 );
    SW_EXPECT_EQUAL( size_t{ 2 }, takeChanges( slots, RHIShaderSlotType::ShaderResource ).size() );

    context.setPipelineState( RHIPipelineStateHandle{ 10 } );
    SW_EXPECT_TRUE( slots.isBound( RHIShaderSlotType::ShaderResource, 4 ) );
    SW_EXPECT_FALSE( slots.isDirty( RHIShaderSlotType::ShaderResource ) );
    SW_EXPECT_TRUE( context.getBindings()._geometry._arrVertexSlot[0]._buffer == RHIBufferHandle{ 5 } );

    context.setPipelineState( RHIPipelineStateHandle{ 11 } );
    SW_EXPECT_FALSE( slots.isBound( RHIShaderSlotType::ShaderResource, 4 ) );
    SW_EXPECT_FALSE( slots.isBound( RHIShaderSlotType::ConstantBuffer, 0 ) );
    SW_EXPECT_TRUE( context.getBindings()._geometry._arrVertexSlot[0]._buffer == nullptr );
    const vector<pair<uint32, RHIDescriptorIndex>> listChange = takeChanges( slots, RHIShaderSlotType::ShaderResource );
    SW_REQUIRE_TRUE( listChange.size() == 2 );
    SW_EXPECT_TRUE( listChange[0].second == kInvalidDescriptorIndex );
    SW_EXPECT_TRUE( listChange[1].second == kInvalidDescriptorIndex );
}

/** @brief [RHIRecordingBindingsTest] 장치에 셰이더 메시지 링이 있으면 PSO 를 걸 때마다 두 단계의 링 칸에 걸리고, 없으면 칸이 비어 있다. 변이: 걸기를 슬롯 비우기 앞에 두면 새 PSO 에서 링이 사라진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, MessageRingFollowsEveryPipeline )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    const RHIShaderSlots&       graphics = context.getBindings().getSlots( RHIBindPoint::Graphics );
    const RHIShaderSlots&       compute  = context.getBindings().getSlots( RHIBindPoint::Compute );

    context.setComputePipelineState( RHIPipelineStateHandle{ 20 } );
    SW_EXPECT_FALSE( compute.isBound( RHIShaderSlotType::UnorderedAccess, shaderslot::kGPUMessageUAV ) );

    device.setGPUMessageUAV( RHIUnorderedAccessIndex{ 6 } );
    context.setComputePipelineState( RHIPipelineStateHandle{ 21 } );
    context.beginRenderPass( makeBackBufferPass() );
    for ( const uint32 pipeline : { 10u, 11u } )
    {
        context.setPipelineState( RHIPipelineStateHandle{ pipeline } );
        SW_EXPECT_TRUE( graphics.isBound( RHIShaderSlotType::UnorderedAccess, shaderslot::kGPUMessageUAV ) );
    }
    SW_EXPECT_TRUE( compute.isBound( RHIShaderSlotType::UnorderedAccess, shaderslot::kGPUMessageUAV ) );
}

/** @brief [RHIRecordingBindingsTest] 렌더 패스를 열면 그래픽스 PSO · 슬롯이 비고 컴퓨트 쪽은 그대로다. */
SW_TEST_CASE( RHIRecordingBindingsTest, OpeningAPassResetsGraphicsOnly )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };

    context.setComputePipelineState( RHIPipelineStateHandle{ 20 } );
    RHICommandListTestAccess::bindComputeUAV( context, RHIUnorderedAccessIndex{ 2 }, 0 );
    context.beginRenderPass( makeBackBufferPass() );
    context.setPipelineState( RHIPipelineStateHandle{ 10 } );
    context.bindStructuredBuffer( RHIBufferSRVIndex{ 7 }, 4 );
    context.endRenderPass();
    context.beginRenderPass( makeBackBufferPass() );
    SW_EXPECT_TRUE( context.getBindings()._graphicsPSO == nullptr );
    SW_EXPECT_FALSE( context.getBindings().getSlots( RHIBindPoint::Graphics ).isBound( RHIShaderSlotType::ShaderResource, 4 ) );
    SW_EXPECT_TRUE( context.getBindings()._computePSO == RHIPipelineStateHandle{ 20 } );
    SW_EXPECT_TRUE( context.getBindings().getSlots( RHIBindPoint::Compute ).isBound( RHIShaderSlotType::UnorderedAccess, 0 ) );
}

/** @brief [RHIRecordingBindingsTest] 루트 상수가 블록을 넘으면 알리고 한 칸도 쓰지 않는다(자르지 않는다). 변이: 자르면 앞 칸이 바뀌어 진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, RootConstantOverflowIsRejected )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    uint32                      arrValue[shaderslot::kRootConstantDwords + 1u]{};
    for ( uint32& value : arrValue )
    {
        value = 0x5Au;
    }
    RHIRecordingBindings::RootConstants& constants = context.getBindings().getRootConstants( RHIBindPoint::Graphics );

    context.setGraphicsRootConstants( shaderslot::kRootConstantDwords, arrValue, 0 ); // 꽉 찬 블록은 된다
    SW_EXPECT_EQUAL( 0x5Au, constants._arrDword[0] );
    constants.markFlushed();
    arrValue[0] = 1u;
    SW_EXPECT_LOG( "RHI.RootConstantsOverflow" );
    context.setGraphicsRootConstants( shaderslot::kRootConstantDwords + 1u, arrValue, 0 );
    context.setGraphicsRootConstants( 2, arrValue, shaderslot::kRootConstantDwords - 1u );
    context.setGraphicsRootConstants( 1, arrValue, 0xFFFFFFFFu );
    SW_EXPECT_EQUAL( 0x5Au, constants._arrDword[0] );
    SW_EXPECT_EQUAL( 0x5Au, constants._arrDword[shaderslot::kRootConstantDwords - 1u] );
    SW_EXPECT_FALSE( constants.isDirty() );
}

/** @brief [RHIRecordingBindingsTest] 컴퓨트와 그래픽스의 루트 상수는 따로이고 바뀐 구간만 낼 것으로 남는다. */
SW_TEST_CASE( RHIRecordingBindingsTest, RootConstantsArePerBindPoint )
{
    test::FakeRHIDevice                  device;
    test::FakeRHICommandContext          context{ device };
    RHIRecordingBindings::RootConstants& graphics = context.getBindings().getRootConstants( RHIBindPoint::Graphics );
    RHIRecordingBindings::RootConstants& compute  = context.getBindings().getRootConstants( RHIBindPoint::Compute );
    SW_EXPECT_TRUE( graphics.isDirty() ); // 새 스트림은 0 을 낸다
    graphics.markFlushed();
    compute.markFlushed();

    const uint32 arrValue[2]{ 3u, 4u };
    context.setComputeRootConstants( 2, arrValue, 5 );
    SW_EXPECT_FALSE( graphics.isDirty() );
    SW_EXPECT_EQUAL( 0u, graphics._arrDword[5] );
    SW_EXPECT_EQUAL( 5u, compute._dirtyBegin );
    SW_EXPECT_EQUAL( 7u, compute._dirtyEnd );
    SW_EXPECT_EQUAL( 4u, compute._arrDword[6] );
}

/**
 * @brief [RHIRecordingBindingsTest] 셰이더 블록과 C++ 쓰기의 대조 — PSO 앞의 쓰기도 그 PSO 몫이고, 같은 PSO 의 다음 드로우는 앞 쓰기를 물려받는다. 읽는데 안 쓴 칸 · 블록 밖 칸만 걸린다.
 * @details 변이: `beginPipeline` 이 받지 않은 쓰기를 버리면 PSO 앞에서 쓴 패스가 걸리고, `consumeForDraw` 가 블록 없는 셰이더(0 칸)에도 블록 밖을 보면 깊이 변형이 걸린다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, RootConstantCoverageAgainstTheShaderBlock )
{
    SW_EXPECT_EQUAL( 0x6u, RHIRecordingBindings::RootConstants::makeDwordMask( 2, 1 ) );
    SW_EXPECT_EQUAL( ~0u, RHIRecordingBindings::RootConstants::makeDwordMask( 32, 0 ) );

    RHIRecordingBindings::RootConstants constants{};
    constants._pendingMask = RHIRecordingBindings::RootConstants::makeDwordMask( 3, 0 ); // PSO 앞에서 쓴 세 칸
    constants.beginPipeline( 3 );
    SW_EXPECT_EQUAL( 0u, constants.consumeForDraw() );
    SW_EXPECT_EQUAL( 0u, constants.consumeForDraw() ); // 같은 PSO 의 다음 드로우는 앞 값을 읽는다

    constants.beginPipeline( 4 ); // 새 PSO 는 넷을 읽는데 아무것도 쓰지 않았다
    constants._pendingMask = RHIRecordingBindings::RootConstants::makeDwordMask( 3, 0 );
    SW_EXPECT_EQUAL( 0x8u, constants.consumeForDraw() );

    constants.beginPipeline( 2 ); // C++ 가 셋을 쓰는데 블록은 둘이다
    constants._pendingMask = RHIRecordingBindings::RootConstants::makeDwordMask( 3, 0 );
    SW_EXPECT_EQUAL( 0x4u, constants.consumeForDraw() );

    constants.beginPipeline( 0 ); // 블록을 지운 셰이더는 보지 않는다
    constants._pendingMask = RHIRecordingBindings::RootConstants::makeDwordMask( 3, 0 );
    SW_EXPECT_EQUAL( 0u, constants.consumeForDraw() );
}

/** @brief [RHIRecordingBindingsTest] 드로우 · 디스패치가 대조를 부르고 어긋나면 알린다. 변이: 드로우 입구에서 `validateRootConstants` 를 빼면 로그가 없다. */
SW_TEST_CASE( RHIRecordingBindingsTest, DrawReportsRootConstantsTheShaderDoesNotGet )
{
    test::FakeRHIDevice                  device;
    test::FakeRHICommandContext          context{ device };
    RHIRecordingBindings::RootConstants& graphics = context.getBindings().getRootConstants( RHIBindPoint::Graphics );
    context.beginRenderPass( makeBackBufferPass() );
    const uint32 arrValue[2]{ 3u, 4u };

    graphics.beginPipeline( 2 ); // 두 칸을 읽는 셰이더를 건 것과 같다(가짜 팩토리는 리플렉션이 없다)
    context.setGraphicsRootConstants( 2, arrValue, 0 );
    context.draw( 3, 0 ); // 맞으면 알리지 않는다

    graphics.beginPipeline( 3 );
    context.setGraphicsRootConstants( 2, arrValue, 0 );
    SW_EXPECT_LOG( "RHI.RootConstantsMismatch" );
    context.draw( 3, 0 );
}

/** @brief [RHIRecordingBindingsTest] 범위 밖 슬롯 · 종류에 맞지 않는 슬롯(텍스처를 버퍼 칸에)은 알리고 버린다. 변이: 검사를 빼면 표 밖을 쓴다. */
SW_TEST_CASE( RHIRecordingBindingsTest, SlotOutsideTheRangeIsRejected )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.ShaderSlotOutOfRange" );
    context.bindConstantBuffer( RHIBufferSRVIndex{ 1 }, RHIShaderSlots::kConstantBufferCount );
    context.bindStructuredBuffer( RHIBufferSRVIndex{ 1 }, RHIShaderSlots::kBufferResourceCount );
    (void)context.bindTextureParameter( RHITextureParameter::makeMaterialSlot( RHIShaderSlots::kShaderResourceCount ), RHITextureSRVIndex{ 1 } ); // 머티리얼 칸 시작(16) + 표 크기는 표 밖
    RHICommandListTestAccess::bindComputeUAV( context, RHIUnorderedAccessIndex{ 1 }, RHIShaderSlots::kUnorderedAccessCount );
    for ( const RHIShaderSlots& slots : context.getBindings()._arrSlots )
    {
        for ( const RHIShaderSlots::Mask& mask : slots._arrBoundMask )
        {
            SW_EXPECT_FALSE( mask.any() );
        }
    }
}

/** @brief [RHIRecordingBindingsTest] 무효 번호는 칸을 뗀다 — 앞 번호가 남지 않는다. */
SW_TEST_CASE( RHIRecordingBindingsTest, InvalidIndexUnbindsTheSlot )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    RHIShaderSlots&             slots = context.getBindings().getSlots( RHIBindPoint::Graphics );
    context.bindStructuredBuffer( RHIBufferSRVIndex{ 7 }, 4 );
    (void)takeChanges( slots, RHIShaderSlotType::ShaderResource );
    context.bindStructuredBuffer( kInvalidDescriptorIndex, 4 );
    SW_EXPECT_FALSE( slots.isBound( RHIShaderSlotType::ShaderResource, 4 ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, takeChanges( slots, RHIShaderSlotType::ShaderResource ).size() );
}

/** @brief [RHIRecordingBindingsTest] 바뀐 비트 소비는 종류를 가리지 않고 한 번만 참이다(WebGPU 의 그룹 메모가 기댄다). 변이: 한 종류만 보거나 비트를 남기면 진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, ConsumeDirtyReportsAnyTypeOnce )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    RHIShaderSlots&             slots = context.getBindings().getSlots( RHIBindPoint::Graphics );
    (void)slots.consumeDirty();
    SW_EXPECT_FALSE( slots.consumeDirty() );
    context.bindStructuredBuffer( RHIBufferSRVIndex{ 7 }, 4 );
    SW_EXPECT_TRUE( slots.consumeDirty() );
    SW_EXPECT_FALSE( slots.consumeDirty() );
    SW_EXPECT_FALSE( slots.isDirty( RHIShaderSlotType::ShaderResource ) );
}

/** @brief [RHIRecordingBindingsTest] 에뮬 bindless 장치에서 엔진 역할 텍스처는 역할 칸에 걸리고 셰이더 번호는 0 이다. 변이: 칸에 걸지 않거나 번호를 그대로 넘기면 진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, EngineRoleTextureBindsTheRoleSlot )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    RHIShaderSlots&             slots = context.getBindings().getSlots( RHIBindPoint::Graphics );

    context.beginRenderPass( makeBackBufferPass() );
    context.setPipelineState( RHIPipelineStateHandle{ 10 } );
    (void)takeChanges( slots, RHIShaderSlotType::ShaderResource );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( context.bindTextureParameter( EngineTextureRole::SourceColor, RHITextureSRVIndex{ 9 } ) ) );
    const vector<pair<uint32, RHIDescriptorIndex>> listChange = takeChanges( slots, RHIShaderSlotType::ShaderResource );
    SW_REQUIRE_TRUE( listChange.size() == 1 );
    SW_EXPECT_EQUAL( RHITextureParameter( EngineTextureRole::SourceColor ).getEmulatedRegister(), listChange[0].first );
    SW_EXPECT_TRUE( listChange[0].second == RHIDescriptorIndex{ 9 } );
}

/**
 * @brief [RHIRecordingBindingsTest] 칸 번호가 64 를 넘는 역할도 걸리고, 비워지고, 다시 난다. 낮은 칸과 섞이지 않는다
 * @details 변이: 칸 비트를 uint64 하나로 되돌리면 `1 << 64` 가 칸 0 의 비트가 되어(x86 의 시프트는 폭으로 나눈 나머지다) 칸 0 이 걸린 것으로 보여 진다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, RolePastSixtyFourSlotsBinds )
{
    constexpr uint32            kSlot = RHITextureParameter( EngineTextureRole::WaterRipple ).getEmulatedRegister();
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    RHIShaderSlots&             slots = context.getBindings().getSlots( RHIBindPoint::Graphics );
    SW_REQUIRE_TRUE( kSlot >= 64u );

    context.beginRenderPass( makeBackBufferPass() );
    context.setPipelineState( RHIPipelineStateHandle{ 10 } );
    (void)takeChanges( slots, RHIShaderSlotType::ShaderResource );
    (void)context.bindTextureParameter( EngineTextureRole::WaterRipple, RHITextureSRVIndex{ 9 } );
    SW_EXPECT_TRUE( slots.isBound( RHIShaderSlotType::ShaderResource, kSlot ) );
    SW_EXPECT_FALSE( slots.isBound( RHIShaderSlotType::ShaderResource, kSlot % 64u ) );
    vector<pair<uint32, RHIDescriptorIndex>> listChange = takeChanges( slots, RHIShaderSlotType::ShaderResource );
    SW_REQUIRE_TRUE( listChange.size() == 1 );
    SW_EXPECT_EQUAL( kSlot, listChange[0].first );
    SW_EXPECT_TRUE( listChange[0].second == RHIDescriptorIndex{ 9 } );

    slots.markAllDirty();
    SW_EXPECT_EQUAL( size_t{ 1 }, takeChanges( slots, RHIShaderSlotType::ShaderResource ).size() );

    context.setPipelineState( RHIPipelineStateHandle{ 11 } );
    listChange = takeChanges( slots, RHIShaderSlotType::ShaderResource );
    SW_REQUIRE_TRUE( listChange.size() == 1 );
    SW_EXPECT_EQUAL( kSlot, listChange[0].first );
    SW_EXPECT_TRUE( listChange[0].second == kInvalidDescriptorIndex );
}

/** @brief [RHIRecordingBindingsTest] 셰이더 번호 규약 — 네이티브는 자리와 상관없이 SRV 번호, 에뮬은 머티리얼 칸만 서수이고 나머지는 0 이다. 변이: 규약을 한 자리라도 바꾸면 진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, ShaderIndexFollowsTheParameterType )
{
    constexpr RHITextureSRVIndex  kSRV{ 41 };
    constexpr RHITextureParameter kRole{ EngineTextureRole::SceneDepth };
    constexpr RHITextureParameter kMaterial = RHITextureParameter::makeMaterialSlot( 3 );
    static_assert( kRole.getShaderIndex( true, kSRV ) == 41u && kMaterial.getShaderIndex( true, kSRV ) == 41u, "네이티브는 SRV 번호다" );
    static_assert( kRole.getShaderIndex( false, kSRV ) == 0u && kMaterial.getShaderIndex( false, kSRV ) == 3u, "에뮬은 머티리얼 칸만 서수다" );
    static_assert( kRole.getEmulatedRegister() == RHITextureParameter( EngineTextureRole::SceneDepth ).getEmulatedRegister(), "엔진 역할은 역할 칸에 건다" );
    static_assert( kMaterial.getEmulatedRegister() == shaderslot::kMaterialTexture0 + 3u, "머티리얼 칸" );
    SW_EXPECT_EQUAL( 41u, kRole.getShaderIndex( true, kSRV ) ); // static_assert 만 있으면 테스트가 비어 보고된다
}

/** @brief [RHIRecordingBindingsTest] 에뮬 bindless 장치에서 머티리얼 칸 텍스처는 그 서수의 칸에 걸리고 셰이더 번호는 서수다. 변이: 0 을 돌려주거나 칸 0 에 걸면 진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, MaterialTextureBindsTheOrdinalSlot )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    RHIShaderSlots&             slots = context.getBindings().getSlots( RHIBindPoint::Graphics );

    context.beginRenderPass( makeBackBufferPass() );
    context.setPipelineState( RHIPipelineStateHandle{ 10 } );
    (void)takeChanges( slots, RHIShaderSlotType::ShaderResource );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( context.bindTextureParameter( RHITextureParameter::makeMaterialSlot( 2 ), RHITextureSRVIndex{ 9 } ) ) );
    const vector<pair<uint32, RHIDescriptorIndex>> listChange = takeChanges( slots, RHIShaderSlotType::ShaderResource );
    SW_REQUIRE_TRUE( listChange.size() == 1 );
    SW_EXPECT_EQUAL( shaderslot::kMaterialTexture0 + 2u, listChange[0].first );
    SW_EXPECT_TRUE( listChange[0].second == RHIDescriptorIndex{ 9 } );
}

/**
 * @brief [RHIRecordingBindingsTest] 인덱스 버퍼를 0 이 아닌 오프셋에 건 간접 인덱스 그리기는 어느 백엔드에도 닿지 않는다(GL 만 오프셋을 빠뜨렸다)
 * @details 변이: 입구 검사를 빼면 첫 그리기가 백엔드에 닿아 진다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, IndirectIndexedDrawNeedsZeroIndexOffset )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    device.recordBufferType( RHIBufferHandle{ 5 }, RHIBufferType::Structured );
    context.beginRenderPass( makeBackBufferPass() );
    SW_EXPECT_LOG( "RHI.IndirectIndexOffset" );
    context.setIndexBuffer( RHIBufferHandle{ 3 }, 4, 64 );
    context.drawIndexedIndirect( RHIBufferHandle{ 5 }, 0, 1, nullptr, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );
    context.setIndexBuffer( RHIBufferHandle{ 3 }, 4, 0 );
    context.drawIndexedIndirect( RHIBufferHandle{ 5 }, 0, 1, nullptr, 0 );
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );
}

/**
 * @brief [RHIRecordingBindingsTest] 백엔드가 타깃을 못 걸어 Failed · NoBackBuffer 로 답한 패스의 드로우는 백엔드에 닿지 않는다(DX11 이 늘 Begun 이던 결함)
 * @details Failed 는 알리고 버리고, NoBackBuffer(최소화 · 백버퍼 RTV 없음)는 조용히 버린다. 용도가 틀린 타깃은 백엔드에 닿기 전에 공용 입구가 거절한다
 *          (PassOnUnusableTargetIsNotOpened). 변이: 기반이 Begun 이 아닌 결과를 열린 패스로 다루면 드로우 수가 오른다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, UnboundTargetPassDropsDraws )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    context._beginResult = RHIRenderPassBeginResult::Failed;
    context.beginRenderPass( makeBackBufferPass() );
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_LOG( "RHI.DrawSkippedNoRenderPass" );
    context.draw( 3, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );
    context.endRenderPass();
    SW_EXPECT_EQUAL( 0u, context._endNativeCount );

    context._beginResult = RHIRenderPassBeginResult::NoBackBuffer;
    context.beginRenderPass( makeBackBufferPass() );
    context.draw( 3, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );

    context._beginResult = RHIRenderPassBeginResult::Begun;
    context.beginRenderPass( makeBackBufferPass() );
    context.draw( 3, 0 );
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );
}

/**
 * @brief [RHIRecordingBindingsTest] 컬러도 깊이도 없는 패스(`depthOnly(0)`)는 백엔드에 닿지 않고 알린다. 그 패스의 드로우도 버린다
 * @details DX11 · GL · WebGPU 는 타깃 없이 열어 드로우가 아무 데도 쓰지 않았다. 변이: 공용 입구 검사를 빼면 `beginRenderPassNative` 수가 올라 진다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, PassWithoutAnyTargetIsNotOpened )
{
    test::FakeRHIDevice device;
    device._listDepthTexture = { RHITextureHandle{ 7 } };
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.NullTextureHandle" );
    SW_EXPECT_LOG( "RHI.DrawSkippedNoRenderPass" );
    context.beginRenderPass( RHIRenderPassBeginInfo::depthOnly( RHITextureHandle{ 0 }, RHIRenderPassLoadOp::Clear ) );
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 0u, context._beginNativeCount );
    context.draw( 3, 0 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );

    context.beginRenderPass( RHIRenderPassBeginInfo::depthOnly( RHITextureHandle{ 7 }, RHIRenderPassLoadOp::Clear ) );
    SW_EXPECT_EQUAL( 1u, context._beginNativeCount );
}

/**
 * @brief [RHIRecordingBindingsTest] 그 자리에 쓸 수 없는 타깃(렌더 타깃 용도가 없는 컬러 · 깊이 용도가 없는 깊이 · 1 번 칸의 백버퍼)의 패스는 백엔드에 닿지 않고 알린다. 그 패스의 드로우도 버린다
 * @details DX11 은 RTV · DSV 를 찾지 못해 Failed, DX12 는 오프스크린 뷰가 없어 Failed, GL 은 용도와 상관없이 열었다. 공용 입구가 장치 서술(`describeTexture`)로 거절하므로
 *          실장치 없이 다섯 백엔드의 답을 여기서 본다. 변이: 컬러 용도 검사를 빼면 첫 패스가, 깊이 용도 검사를 빼면 둘째가, 백버퍼 칸 검사를 빼면 셋째가 열려 네이티브 시작 수가 오른다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, PassOnUnusableTargetIsNotOpened )
{
    constexpr RHITextureHandle kColor{ 5 };
    constexpr RHITextureHandle kDepth{ 9 };
    test::FakeRHIDevice        device;
    device._listDepthTexture = { kDepth };
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.RenderPassTargetUnusable" );
    SW_EXPECT_LOG( "RHI.DrawSkippedNoRenderPass" );

    context.beginRenderPass( RHIRenderPassBeginInfo::color( kDepth, RHIRenderPassLoadOp::Clear ) ); // 깊이 텍스처를 컬러로
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    context.draw( 3, 0 );
    context.beginRenderPass( RHIRenderPassBeginInfo::depthOnly( kColor, RHIRenderPassLoadOp::Clear ) ); // 컬러 텍스처를 깊이로
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    const RHIRenderPassBeginInfo::ColorTarget arrColor[] = {
        RHIRenderPassBeginInfo::ColorTarget{ kColor },
        RHIRenderPassBeginInfo::ColorTarget{ kRHIBackBufferTexture },
    };
    context.beginRenderPass( RHIRenderPassBeginInfo::colors( arrColor, 2 ) );
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 0u, context._beginNativeCount );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );

    device._textureInfo._bRenderTarget = SW_FALSE; // 샘플만 하는 텍스처(임포트한 텍스처의 모양)
    context.beginRenderPass( RHIRenderPassBeginInfo::color( kColor, RHIRenderPassLoadOp::Clear ) );
    SW_EXPECT_EQUAL( 0u, context._beginNativeCount );

    device._textureInfo._bRenderTarget = SW_TRUE;
    context.beginRenderPass( RHIRenderPassBeginInfo::color( kColor, RHIRenderPassLoadOp::Clear ).setDepth( kDepth, RHIRenderPassLoadOp::Clear ) );
    SW_EXPECT_TRUE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 1u, context._beginNativeCount );
}

/**
 * @brief [RHIRecordingBindingsTest] 인덱스 범위 끝이나 시작 정점이 건 버퍼를 넘는 드로우는 백엔드에 닿지 않는다. 인스턴스 슬롯 스트림은 시작 정점으로 보지 않는다.
 * @details 가짜 문맥의 버퍼는 모두 256 바이트다. 변이: 입구 검사를 빼면 넘는 드로우가 백엔드에 닿아 진다. 인스턴스 슬롯을 함께 보면 마지막 드로우가 버려져 진다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, DrawRangePastTheBufferIsDropped )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    context.beginRenderPass( makeBackBufferPass() );
    context.setIndexBuffer( RHIBufferHandle{ 3 }, 4, 0 );
    SW_EXPECT_LOG( "RHI.DrawRangeOutsideBuffer" );
    context.drawIndexedInstanced( 60, 1, 4, 0, 0 ); // 바이트 [16, 256) 끝까지
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );
    context.drawIndexedInstanced( 60, 1, 5, 0, 0 ); // 260 바이트에서 끝난다
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );

    context.setVertexBuffer( 0, RHIBufferHandle{ 4 }, 16, 0 );
    context.draw( 3, 15 ); // 마지막 정점 [240, 256)
    SW_EXPECT_EQUAL( 2u, context._drawNativeCount );
    context.draw( 3, 16 );
    SW_EXPECT_EQUAL( 2u, context._drawNativeCount );

    context.setVertexBuffer( 0, nullptr, 0, 0 );
    context.setVertexBuffer( constant::render::kInstanceSlotStreamSlot, RHIBufferHandle{ 6 }, 16, 0 );
    context.drawInstanced( 3, 1, 100, 0 );
    SW_EXPECT_EQUAL( 3u, context._drawNativeCount );
}

/** @brief [RHIRecordingBindingsTest] 버퍼 크기는 걸 때마다 첫 드로우만 묻고, 다시 걸면 다시 묻는다. 변이: 칸에 적지 않으면 둘째 드로우도 물어 진다. */
SW_TEST_CASE( RHIRecordingBindingsTest, BufferSizeIsAskedOncePerBinding )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    context.beginRenderPass( makeBackBufferPass() );
    context.setIndexBuffer( RHIBufferHandle{ 3 }, 4, 0 );
    context.drawIndexedInstanced( 3, 1, 0, 0, 0 );
    context.drawIndexedInstanced( 3, 1, 3, 0, 0 );
    SW_EXPECT_EQUAL( 1u, context._findBufferBytesCount );

    context.setIndexBuffer( RHIBufferHandle{ 3 }, 4, 0 );
    context.drawIndexedInstanced( 3, 1, 0, 0, 0 );
    SW_EXPECT_EQUAL( 2u, context._findBufferBytesCount );
}

/**
 * @brief [RHIRecordingBindingsTest] 네이티브 스트림이 없는 문맥(빌리지 못한 리스트 · 떼어 낸 문맥)의 기록은 공용 입구가 한 번 알리고 버린다. 백엔드에는 닿지 않는다
 * @details 변이: 입구 하나라도 `isRecordable` 을 빼면 그 일의 네이티브 수가 올라 진다. 패스를 열린 것으로 남기면 isRenderPassOpen 에서 진다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, RecordingWithoutNativeStreamIsDropped )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    context._bNativeStream = SW_FALSE;
    SW_EXPECT_LOG( "RHI.RecordWithoutNativeStream" );
    context.beginRenderPass( makeBackBufferPass() );
    SW_EXPECT_FALSE( context.isRenderPassOpen() );
    SW_EXPECT_EQUAL( 0u, context._beginNativeCount );
    context.draw( 3, 0 );
    const RHITextureTransition transition{ RHITextureHandle{ 3 }, RHITextureState::ShaderResource };
    context.transitionTextures( &transition, 1 );
    context.copyBufferRegion( RHIBufferHandle{ 2 }, 0, RHIBufferHandle{ 1 }, 0, 64 );
    context.dispatchCompute( 1, 1, 1 );
    context.beginEventMarker( "Gate" );
    context.endEventMarker();
    context.writeBreadcrumb( 1 );
    SW_EXPECT_EQUAL( 0u, context._drawNativeCount );
    SW_EXPECT_TRUE( context._listTransitionTexture.empty() );
    SW_EXPECT_EQUAL( 0u, context._copyRegionCount );
    SW_EXPECT_EQUAL( 0u, context._dispatchNativeCount );
    SW_EXPECT_EQUAL( 0u, context._markerNativeCount );

    context._bNativeStream = SW_TRUE;
    context.beginRenderPass( makeBackBufferPass() );
    context.draw( 3, 0 );
    context.beginEventMarker( "Gate" );
    SW_EXPECT_EQUAL( 1u, context._drawNativeCount );
    SW_EXPECT_EQUAL( 1u, context._markerNativeCount );
}

/**
 * @brief [RHIRecordingBindingsTest] 인덱스 폭이 2 · 4 가 아니면 4 로 바꿔 걸지 않고 인덱스 버퍼를 비운다(앞에 건 버퍼도 남기지 않는다)
 * @details 변이: 폭을 4 로 바꿔 걸면 버퍼가 남아 진다.
 */
SW_TEST_CASE( RHIRecordingBindingsTest, InvalidIndexStrideUnbindsTheIndexBuffer )
{
    test::FakeRHIDevice         device;
    test::FakeRHICommandContext context{ device };
    SW_EXPECT_LOG( "RHI.IndexStrideInvalid" );
    context.setIndexBuffer( RHIBufferHandle{ 3 }, 2, 0 );
    SW_REQUIRE_TRUE( context.getBindings()._geometry._index._buffer == RHIBufferHandle{ 3 } );
    context.setIndexBuffer( RHIBufferHandle{ 4 }, 3, 0 );
    SW_EXPECT_TRUE( context.getBindings()._geometry._index._buffer == nullptr );
}

SW_TEST_FILE_END()
