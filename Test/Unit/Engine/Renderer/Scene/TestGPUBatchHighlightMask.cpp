// GPUBatchHighlightMaskTest — 배치마다의 강조 방식 비트: 인스턴스 강조를 OR 로 모으고 LOD 단계 배치는 머리를 따르며, 강조 패스는 자기 비트가 없는 배치를 그리지 않는다(nogpu).
#include "pch.h"

#include "Core/Base/EnumUtil.h"

#include "Engine/Graphics/Shader/Binding/GPUInstanceHighlight.h"
#include "Engine/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Renderer/Scene/GPUSceneSnapshot.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGPUBatchHighlightMask )

using namespace sw;

namespace
{
    struct BatchHighlightTestUtil
    {
        /** @brief 차례 구간 [@p base, @p base + @p count) 의 배치입니다. */
        static GPUMeshBatch makeBatch( uint32 base, uint32 count, uint32 lodLevelCount = 0u )
        {
            GPUMeshBatch batch{};
            batch._instanceBase    = base;
            batch._instanceCount   = count;
            batch._visibleBase     = base;
            batch._visibleCapacity = count != 0u ? count : 1u;
            batch._lodLevelCount   = lodLevelCount;
            return batch;
        }
        /** @brief 방식 @p style 로 강조한 인스턴스입니다. */
        static GPUInstance makeInstance( InstanceHighlightStyle style )
        {
            GPUInstance instance{};
            instance._highlight = GPUInstanceHighlight::pack( style, float3{ 1.0f, 0.5f, 0.0f } );
            return instance;
        }
        static uint8 bit( InstanceHighlightStyle style ) { return static_cast<uint8>( EnumUtil::bit<uint32>( style ) ); }
    };
} // namespace

/**
 * @brief [GPUBatchHighlightMaskTest] 배치 비트는 그 배치 인스턴스의 강조 방식 합이고, LOD 단계 배치는 머리의 비트를 받으며, 강조 없는 배치는 0 이다
 * @details 차례 → 칸 표를 거쳐 읽는다(칸 순 배열). 변이: 단계 배치 상속을 빼면 셋째 배치가 0 이 되어 실루엣이 먼 단계에서 사라진다.
 */
SW_TEST_CASE( GPUBatchHighlightMaskTest, MaskIsTheOrOfInstanceStylesAndLODLevelsFollowTheHead )
{
    using Util = BatchHighlightTestUtil;
    // 배치 0 = 칸 {3, 1}(칸 1 이 외곽선), 배치 1 = LOD 머리(칸 {2} 실루엣) + 배치 2 = 그 단계, 배치 3 = 칸 {0}(강조 없음).
    const vector<GPUMeshBatch> listBatch{ Util::makeBatch( 0u, 2u ), Util::makeBatch( 2u, 1u, 2u ), Util::makeBatch( 3u, 0u ), Util::makeBatch( 3u, 1u ) };
    const vector<uint32>       listOrderSlot{ 3u, 1u, 2u, 0u };
    const vector<GPUInstance>  listInstance{ Util::makeInstance( InstanceHighlightStyle::None ), Util::makeInstance( InstanceHighlightStyle::Outline ),
                                            Util::makeInstance( InstanceHighlightStyle::OccludedFill ), Util::makeInstance( InstanceHighlightStyle::None ) };
    vector<uint8>              listMask;
    const uint8                sceneMask = GPUSceneBuilder::computeBatchHighlightMasks( vector_reference<const GPUMeshBatch>( listBatch ), listOrderSlot, listInstance, listMask );

    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listMask.size() ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::Outline ) ), static_cast<uint32>( listMask[0] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( listMask[1] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( listMask[2] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( listMask[3] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::Outline ) | Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( sceneMask ) );
}

/**
 * @brief [GPUBatchHighlightMaskTest] 강조 패스는 자기 방식의 비트가 있는 배치만 그리고(대상 없는 배치는 그리기 호출 0), 강조 패스가 아닌 패스는 배치 비트와 무관하게 그린다
 * @details 드로우 루프(`FrameRecorder::drawBatchRound` · `countDrawGroup`)가 이 판정으로 배치를 건너뛴다. 실루엣 두 패스는 단색 · 외곽선 실루엣을 함께 본다.
 */
SW_TEST_CASE( GPUBatchHighlightMaskTest, HighlightPassesSkipBatchesWithoutTheirStyle )
{
    using Util                     = BatchHighlightTestUtil;
    GPUMeshBatch plain             = Util::makeBatch( 0u, 4u );
    GPUMeshBatch outlined          = Util::makeBatch( 4u, 1u );
    outlined._highlightStyleMask   = Util::bit( InstanceHighlightStyle::Outline );
    GPUMeshBatch silhouette        = Util::makeBatch( 5u, 1u );
    silhouette._highlightStyleMask = Util::bit( InstanceHighlightStyle::OccludedOutline );

    const uint8 outlinePass  = RenderPassKindInfo::find( RenderPassKind::HighlightOutline ).getHighlightStyleMask();
    const uint8 occludedPass = RenderPassKindInfo::find( RenderPassKind::HighlightOccluded ).getHighlightStyleMask();
    const uint8 maskPass     = RenderPassKindInfo::find( RenderPassKind::HighlightOccludedMask ).getHighlightStyleMask();
    const uint8 opaquePass   = RenderPassKindInfo::find( RenderPassKind::ForwardOpaque ).getHighlightStyleMask();
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( opaquePass ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( occludedPass ), static_cast<uint32>( maskPass ) );

    SW_EXPECT_FALSE( FrameRecorder::shouldDrawHighlightBatch( outlinePass, plain ) );
    SW_EXPECT_FALSE( FrameRecorder::shouldDrawHighlightBatch( occludedPass, plain ) );
    SW_EXPECT_TRUE( FrameRecorder::shouldDrawHighlightBatch( outlinePass, outlined ) );
    SW_EXPECT_FALSE( FrameRecorder::shouldDrawHighlightBatch( occludedPass, outlined ) );
    SW_EXPECT_TRUE( FrameRecorder::shouldDrawHighlightBatch( occludedPass, silhouette ) );
    SW_EXPECT_FALSE( FrameRecorder::shouldDrawHighlightBatch( outlinePass, silhouette ) );
    SW_EXPECT_TRUE( FrameRecorder::shouldDrawHighlightBatch( opaquePass, plain ) );
}

SW_TEST_FILE_END()
