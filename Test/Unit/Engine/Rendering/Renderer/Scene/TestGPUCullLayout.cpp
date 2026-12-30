// GPUCullLayoutTest — 컬링 슬롯들이 나눠 쓰는 버퍼의 구간(`GPUCullLayout`)이 겹치지 않고 빈틈없이 이어지는지 봅니다(nogpu).
#include "pch.h"

#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Command/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGPUCulling.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct GPUCullLayoutTestAccess @brief `GPUCullLayout` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUCullLayoutTestAccess
    {
        static constexpr uint32 computeBlockStart( uint32 visibleBase, uint32 batchIndex ) { return ( visibleBase >> SW_CULL_COMPACT_BLOCK_SHIFT ) + batchIndex; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestGPUCullLayout )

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
 * @brief [GPUCullLayoutTest] 차례 보존 압축의 배치별 블록 칸이 겹치지 않고 블록 칸 수 안에 든다(gpu_cull.hlsl computeBlockStart · 흩뿌리기의 이분 탐색)
 * @details 배치 b 의 블록은 (가시 구간 시작 / 64) + b 부터 칸 수 / 64(올림) 개다. 64 의 배수가 아닌 구간 · 빈 배치 · 한 칸 배치를 섞어 이어 붙인다.
 *          변이: 배치 번호를 더하지 않으면 64 칸 안에 끝나는 배치 둘이 한 블록을 나눠 진다. 블록 칸 수에서 배치 수를 빼면 마지막 블록이 넘어 진다.
 */
SW_TEST_CASE( GPUCullLayoutTest, CompactBlocksDoNotOverlap )
{
    const uint32     arrCapacity[] = { 1u, 63u, 64u, 65u, 0u, 2u, 127u, 129u, 1u, 1u, 200u, 64u };
    constexpr uint32 kBatchCount   = static_cast<uint32>( sizeof( arrCapacity ) / sizeof( arrCapacity[0] ) );
    uint32           visibleBase   = 0u;
    uint32           nextFree      = 0u; // 앞 배치 블록의 끝
    for ( uint32 batchIndex = 0; batchIndex < kBatchCount; ++batchIndex )
    {
        const uint32 blockStart = GPUCullLayoutTestAccess::computeBlockStart( visibleBase, batchIndex );
        const uint32 blockCount = ( arrCapacity[batchIndex] + 63u ) / 64u;
        SW_EXPECT_TRUE( blockStart >= nextFree );
        nextFree = blockStart + blockCount;
        visibleBase += arrCapacity[batchIndex];
    }
    SW_EXPECT_TRUE( nextFree <= GPUCullLayout::computeBlockWords( visibleBase, kBatchCount ) );
    SW_EXPECT_EQUAL( 2u * visibleBase + 2u * GPUCullLayout::computeBlockWords( visibleBase, kBatchCount ), GPUCullLayout::computeVisiblePerSlot( visibleBase, kBatchCount ) );
}

/**
 * @brief [GPUCullLayoutTest] 컬링 상수(뷰 표, scene_compute_params.hlsli `GPUCullParams` · `GPUCullView`)의 C++ 배치가 상수 버퍼 배치(16 바이트 칸)와 같다
 * @details 앞 칸 32 바이트(장면 크기 넷 · 행 수 uint4) 뒤에 행이 256 바이트씩 이어진다. 변이: 행에 칸을 더하거나 앞 칸의 채움을 빼면 셰이더가 다음 행의 절두체를 읽어 진다.
 */
SW_TEST_CASE( GPUCullLayoutTest, CullParamsMatchShaderLayout )
{
    using Params = shadermath::GPUCullParams;
    SW_EXPECT_EQUAL( 32u, static_cast<uint32>( offsetof( Params, _views ) ) );
    SW_EXPECT_EQUAL( 256u, static_cast<uint32>( sizeof( shadermath::GPUCullView ) ) );
    SW_EXPECT_EQUAL( 32u + FrameGPUCulling::kMaxCullViewsPerDispatch * 256u, static_cast<uint32>( sizeof( Params ) ) );
    SW_EXPECT_EQUAL( 208u, static_cast<uint32>( offsetof( shadermath::GPUCullView, _hzbDepthBias ) ) );
    SW_EXPECT_EQUAL( 224u, static_cast<uint32>( offsetof( shadermath::GPUCullView, _bLODStateReset ) ) );
    SW_EXPECT_EQUAL( 240u, static_cast<uint32>( offsetof( shadermath::GPUCullView, _viewMask ) ) );
    SW_EXPECT_TRUE( sizeof( Params ) <= size_t{ 16 } * 1024u ); // GL UBO 최소 상한(GL_MAX_UNIFORM_BLOCK_SIZE 16 KB) 안이어야 GL · GLES 가 표를 한 블록으로 받는다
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

SW_TEST_FILE_END()
