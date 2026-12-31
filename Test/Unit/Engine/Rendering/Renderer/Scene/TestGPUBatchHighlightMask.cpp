// GPUBatchHighlightMaskTest — 배치마다의 강조 방식 비트: 인스턴스 강조를 OR 로 모으고 LOD 단계 배치는 머리를 따르며, 강조 패스는 자기 비트가 없는 배치를 그리지 않는다(nogpu).
#include "pch.h"

#include "Core/Base/EnumUtil.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUInstanceHighlight.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"
#include "Unit/Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutorTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUSceneBuilderTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestBatch.h"

SW_TEST_FILE_BEGIN( TestGPUBatchHighlightMask )

using namespace sw;

namespace
{
    struct BatchHighlightTestUtil
    {
        /** @brief 배치 @p batchIndex 에 실린, 방식 @p style 로 강조한 인스턴스입니다. */
        static GPUInstance makeInstance( InstanceHighlightStyle style, uint32 batchIndex )
        {
            GPUInstance instance{};
            instance._meshBatchIndex = batchIndex;
            instance._highlight      =GPUInstanceHighlight::pack( InstanceHighlight{
                style, float3{ 1.0f, 0.5f, 0.0f }
            } );
            return instance;
        }
        static uint8 bit( InstanceHighlightStyle style ) { return static_cast<uint8>( EnumUtil::bit<uint32>( style ) ); }
    };
} // namespace

/**
 * @brief [GPUBatchHighlightMaskTest] 배치 비트는 그 배치 인스턴스의 강조 방식 합이고, LOD 단계 배치는 머리의 비트를 받으며, 강조 없는 배치는 0 이다
 * @details 칸 순 배열이라 칸마다 적힌 배치 번호로 모은다. 변이: 단계 배치 상속을 빼면 셋째 배치가 0 이 되어 실루엣이 먼 단계에서 사라진다.
 */
SW_TEST_CASE( GPUBatchHighlightMaskTest, MaskIsTheOrOfInstanceStylesAndLODLevelsFollowTheHead )
{
    using Util = BatchHighlightTestUtil;
    // 배치 0 = 칸 {3, 1}(칸 1 이 외곽선), 배치 1 = LOD 머리(칸 {2} 실루엣) + 배치 2 = 그 단계, 배치 3 = 칸 {0}(강조 없음).
    GPUMeshBatch lodLevel     = test::GPUTestBatch::make( 3u, 0u );
    lodLevel._visibleCapacity = 1u; // 인스턴스 없는 LOD 단계 배치도 가시 칸을 하나 둔다
    const vector<GPUMeshBatch> listBatch{ test::GPUTestBatch::make( 0u, 2u ), test::GPUTestBatch::make( 2u, 1u, 2u ), lodLevel, test::GPUTestBatch::make( 3u, 1u ) };
    const vector<GPUInstance>  listInstance{ Util::makeInstance( InstanceHighlightStyle::None, 3u ), Util::makeInstance( InstanceHighlightStyle::Outline, 0u ),
                                             Util::makeInstance( InstanceHighlightStyle::OccludedFill, 1u ), Util::makeInstance( InstanceHighlightStyle::None, 0u ) };
    vector<uint8>              listMask;
    const uint8                sceneMask = GPUSceneBuilderTestAccess::computeBatchHighlightMasks( vector_reference<const GPUMeshBatch>( listBatch ), listInstance, listMask );

    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listMask.size() ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::Outline ) ), static_cast<uint32>( listMask[0] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( listMask[1] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( listMask[2] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listMask[3] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::Outline ) | Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( sceneMask ) );
}

/**
 * @brief [GPUBatchHighlightMaskTest] 강조한 칸 찾기를 워커에 나눠도 배치 비트가 직렬과 같고, 불투명 배치 밖을 가리키는 칸(투명 · 구멍)은 세지 않는다
 * @details 찾기 블록(4096 칸) 여럿에 걸친다. 변이: 배치 번호 상한 검사를 빼면 투명 배치의 칸이 배열 밖을 쓴다.
 */
SW_TEST_CASE( GPUBatchHighlightMaskTest, ParallelScanMatchesSerial )
{
    using Util                    = BatchHighlightTestUtil;
    constexpr uint32 kCount       = 20000;
    constexpr uint32 kOpaqueCount = 3;
    constexpr uint32 kPerBatch    = kCount / kOpaqueCount;

    const vector<GPUMeshBatch> listBatch{ test::GPUTestBatch::make( 0u, kPerBatch ), test::GPUTestBatch::make( kPerBatch, kPerBatch ), test::GPUTestBatch::make( kPerBatch * 2u, kPerBatch ) };
    vector<GPUInstance>        listInstance;
    for ( uint32 slot = 0; slot < kCount; ++slot )
    {
        listInstance.push_back( Util::makeInstance( InstanceHighlightStyle::None, slot % kOpaqueCount ) );
    }
    listInstance[9000]  = Util::makeInstance( InstanceHighlightStyle::Outline, 1u );
    listInstance[19999] = Util::makeInstance( InstanceHighlightStyle::OccludedFill, 1u );
    listInstance[12000] = Util::makeInstance( InstanceHighlightStyle::Sense, kOpaqueCount ); // 불투명 배치 뒤(투명)

    const vector_reference<const GPUMeshBatch> batches( listBatch );
    vector<uint8>                              listSerial;
    vector<uint8>                              listParallel;
    uint8                                      serialMask   = 0;
    uint8                                      parallelMask = 0;
    {
        const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runSerially };
        serialMask = GPUSceneBuilderTestAccess::computeBatchHighlightMasks( batches, listInstance, listSerial );
    }
    {
        const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
        parallelMask = GPUSceneBuilderTestAccess::computeBatchHighlightMasks( batches, listInstance, listParallel );
    }
    const uint8 expected = static_cast<uint8>( Util::bit( InstanceHighlightStyle::Outline ) | Util::bit( InstanceHighlightStyle::OccludedFill ) );
    SW_EXPECT_TRUE( listSerial == ( vector<uint8>{ uint8{ 0 }, expected, uint8{ 0 } } ) );
    SW_EXPECT_TRUE( listParallel == listSerial );
    SW_EXPECT_EQUAL( static_cast<uint32>( expected ), static_cast<uint32>( serialMask ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( serialMask ), static_cast<uint32>( parallelMask ) );
}

/**
 * @brief [GPUBatchHighlightMaskTest] 강조 패스는 자기 방식의 비트가 있는 배치만 그리고(대상 없는 배치는 그리기 호출 0), 강조 패스가 아닌 패스는 배치 비트와 무관하게 그린다
 * @details 드로우 루프(`FrameGraphExecutor::drawBatchRound` · `countDrawGroup`)가 이 판정으로 배치를 건너뛴다. 실루엣 두 패스는 단색 · 외곽선 실루엣을 함께 본다.
 */
SW_TEST_CASE( GPUBatchHighlightMaskTest, HighlightPassesSkipBatchesWithoutTheirStyle )
{
    using Util                     = BatchHighlightTestUtil;
    GPUMeshBatch plain             = test::GPUTestBatch::make( 0u, 4u );
    GPUMeshBatch outlined          = test::GPUTestBatch::make( 4u, 1u );
    outlined._highlightStyleMask   = Util::bit( InstanceHighlightStyle::Outline );
    GPUMeshBatch silhouette        = test::GPUTestBatch::make( 5u, 1u );
    silhouette._highlightStyleMask = Util::bit( InstanceHighlightStyle::OccludedOutline );

    const uint8 outlinePass  = RenderPassTypeInfo::find( "HighlightOutline" ).getHighlightStyleMask();
    const uint8 occludedPass = RenderPassTypeInfo::find( "HighlightOccluded" ).getHighlightStyleMask();
    const uint8 maskPass     = RenderPassTypeInfo::find( "HighlightOccludedMask" ).getHighlightStyleMask();
    const uint8 opaquePass   = RenderPassTypeInfo::find( "ForwardOpaque" ).getHighlightStyleMask();
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( opaquePass ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( occludedPass ), static_cast<uint32>( maskPass ) );

    SW_EXPECT_FALSE( FrameGraphExecutorTestAccess::shouldDrawHighlightBatch( outlinePass, plain ) );
    SW_EXPECT_FALSE( FrameGraphExecutorTestAccess::shouldDrawHighlightBatch( occludedPass, plain ) );
    SW_EXPECT_TRUE( FrameGraphExecutorTestAccess::shouldDrawHighlightBatch( outlinePass, outlined ) );
    SW_EXPECT_FALSE( FrameGraphExecutorTestAccess::shouldDrawHighlightBatch( occludedPass, outlined ) );
    SW_EXPECT_TRUE( FrameGraphExecutorTestAccess::shouldDrawHighlightBatch( occludedPass, silhouette ) );
    SW_EXPECT_FALSE( FrameGraphExecutorTestAccess::shouldDrawHighlightBatch( outlinePass, silhouette ) );
    SW_EXPECT_TRUE( FrameGraphExecutorTestAccess::shouldDrawHighlightBatch( opaquePass, plain ) );
}

SW_TEST_FILE_END()
