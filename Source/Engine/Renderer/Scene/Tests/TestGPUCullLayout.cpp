// GPUCullLayoutTest — 컬링 슬롯들이 나눠 쓰는 버퍼의 구간(`GPUCullLayout`)이 겹치지 않고 빈틈없이 이어지는지 봅니다(nogpu).
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Graphics/RHI/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Renderer/Scene/GPUScene.h"

using namespace sw;

/**
 * @brief [GPUCullLayoutTest] 슬롯 n 의 구간은 앞 슬롯의 끝에서 시작하고 마지막 구간의 끝이 버퍼 원소 수다(간접 인자 · 가시 목록 · LOD 전환 상태)
 * @details 컬링 · 정렬 · 압축 커널과 그리기가 같은 시작(`getArgsBase` · `getVisibleBase` · `getLODStateBase`)을 쓴다. 변이: 시작을 (슬롯 - 1) × 수로 잡거나
 *          원소 수를 슬롯 수 - 1 로 곱하면 진다. LOD 그룹이 없으면(슬롯당 0) 모든 시작이 0 이고 버퍼가 없다.
 */
SW_TEST_CASE( GPUCullLayoutTest, SegmentsAreContiguous )
{
    GPUCullLayout layout{};
    layout._slotCount       = 5u;
    layout._argsPerSlot     = 31u; // 배치 10 · 압축 구간 세 겹 · 통계 칸
    layout._visiblePerSlot  = 1000u;
    layout._lodStatePerSlot = 0u;
    for ( uint32 slot = 0; slot < layout._slotCount; ++slot )
    {
        SW_EXPECT_EQUAL( slot * 31u, layout.getArgsBase( slot ) );
        SW_EXPECT_EQUAL( slot * 1000u, layout.getVisibleBase( slot ) );
        SW_EXPECT_EQUAL( 0u, layout.getLODStateBase( slot ) );
        if ( slot + 1u < layout._slotCount )
        {
            SW_EXPECT_EQUAL( layout.getArgsBase( slot ) + layout._argsPerSlot, layout.getArgsBase( slot + 1u ) );
            SW_EXPECT_EQUAL( layout.getVisibleBase( slot ) + layout._visiblePerSlot, layout.getVisibleBase( slot + 1u ) );
        }
    }
    SW_EXPECT_EQUAL( layout.getArgsBase( layout._slotCount - 1u ) + layout._argsPerSlot, layout.getArgsCount() );
    SW_EXPECT_EQUAL( layout.getVisibleBase( layout._slotCount - 1u ) + layout._visiblePerSlot, layout.getVisibleCount() );
    SW_EXPECT_EQUAL( 0u, layout.getLODStateCount() );

    layout._lodStatePerSlot = 77u;
    SW_EXPECT_EQUAL( 4u * 77u, layout.getLODStateBase( 4u ) );
    SW_EXPECT_EQUAL( 5u * 77u, layout.getLODStateCount() );
}

/**
 * @brief [GPUCullLayoutTest] 컬링 상수(뷰 표)의 바이트 배치가 셰이더(gpu_cull.hlsl `CullParams` · `CullView`)와 같다
 * @details 앞 칸 32 바이트(장면 크기 넷 · 행 수 uint4) 뒤에 행이 304 바이트씩 이어진다. 변이: 행에 칸을 더하거나 앞 칸의 채움을 빼면 셰이더가 다음 행의 절두체를 읽어 진다.
 */
SW_TEST_CASE( GPUCullLayoutTest, CullParamsMatchShaderLayout )
{
    using Params = FrameRendererUtil::GPUCullParams;
    SW_EXPECT_EQUAL( 32u, static_cast<uint32>( offsetof( Params, _arrView ) ) );
    SW_EXPECT_EQUAL( 304u, static_cast<uint32>( sizeof( FrameRendererUtil::GPUCullView ) ) );
    SW_EXPECT_EQUAL( 32u + FrameRendererUtil::kMaxCullViewsPerDispatch * 304u, static_cast<uint32>( sizeof( Params ) ) );
    SW_EXPECT_EQUAL( 272u, static_cast<uint32>( offsetof( FrameRendererUtil::GPUCullView, _arrSegment ) ) );
    SW_EXPECT_EQUAL( 288u, static_cast<uint32>( offsetof( FrameRendererUtil::GPUCullView, _arrVisibility ) ) );
    SW_EXPECT_TRUE( sizeof( Params ) <= 16u * 1024u ); // GL UBO 최소 상한(GL_MAX_UNIFORM_BLOCK_SIZE 16 KB) 안이어야 GL · GLES 가 표를 한 블록으로 받는다
}

/**
 * @brief [GPUCullLayoutTest] 2 단계 가림의 차례 목록 머리가 뒤 단계 간접 디스패치 인자와 같은 배치다(gpu_cull.hlsl appendOccluded · SW_CULL_RESET_ARGS)
 * @details 되돌리기 커널이 머리 앞 세 단어를 `RHIDispatchIndirectCommand` 자리로 옮기고, 목록 길이는 그 뒤 한 단어, 차례는 머리 뒤부터다.
 *          변이: 길이 단어를 0 · 1 · 2 로 옮기면 그룹 수와 겹치고, 머리를 길이 단어까지만 잡으면 첫 차례가 길이를 덮어 진다.
 */
SW_TEST_CASE( GPUCullLayoutTest, OccludedOrderHeaderHoldsDispatchArgs )
{
    SW_EXPECT_EQUAL( static_cast<uint32>( sizeof( RHIDispatchIndirectCommand ) ), SW_OCCLUDED_ORDERS_COUNT_WORD * static_cast<uint32>( sizeof( uint32 ) ) );
    SW_EXPECT_EQUAL( SW_OCCLUDED_ORDERS_COUNT_WORD + 1u, SW_OCCLUDED_ORDERS_HEADER_UINTS );
}
