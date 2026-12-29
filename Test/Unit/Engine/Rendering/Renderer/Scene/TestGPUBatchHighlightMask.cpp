// GPUBatchHighlightMaskTest — 배치마다의 강조 방식 비트: 인스턴스 강조를 OR 로 모으고 LOD 단계 배치는 머리를 따르며, 강조 패스는 자기 비트가 없는 배치를 그리지 않는다(nogpu).
#include "pch.h"

#include "Core/Base/EnumUtil.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPUInstanceHighlight.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneBuilder.h"
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Binding/GPUInstanceHighlightTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Frame/Execute/FrameRecorderTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUSceneBuilderTestAccess.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUTestBatch.h"

SW_TEST_FILE_BEGIN( TestGPUBatchHighlightMask )

using namespace sw;

namespace
{
    struct BatchHighlightTestUtil
    {
        /** @brief 방식 @p style 로 강조한 인스턴스입니다. */
        static GPUInstance makeInstance( InstanceHighlightStyle style )
        {
            GPUInstance instance{};
            instance._highlight = GPUInstanceHighlightTestAccess::pack( style, float3{ 1.0f, 0.5f, 0.0f } );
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
    GPUMeshBatch lodLevel     = test::GPUTestBatch::make( 3u, 0u );
    lodLevel._visibleCapacity = 1u; // 인스턴스 없는 LOD 단계 배치도 가시 칸을 하나 둔다
    const vector<GPUMeshBatch> batches{ test::GPUTestBatch::make( 0u, 2u ), test::GPUTestBatch::make( 2u, 1u, 2u ), lodLevel, test::GPUTestBatch::make( 3u, 1u ) };
    const vector<uint32>       orderSlots{ 3u, 1u, 2u, 0u };
    const vector<GPUInstance>  instances{ Util::makeInstance( InstanceHighlightStyle::None ), Util::makeInstance( InstanceHighlightStyle::Outline ),
                                             Util::makeInstance( InstanceHighlightStyle::OccludedFill ), Util::makeInstance( InstanceHighlightStyle::None ) };
    vector<uint8>              masks;
    const uint8                sceneMask = GPUSceneBuilderTestAccess::computeBatchHighlightMasks( vector_reference<const GPUMeshBatch>( batches ), orderSlots, instances, masks );

    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( masks.size() ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::Outline ) ), static_cast<uint32>( masks[0] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( masks[1] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( masks[2] ) );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( masks[3] ) );
    SW_EXPECT_EQUAL( static_cast<uint32>( Util::bit( InstanceHighlightStyle::Outline ) | Util::bit( InstanceHighlightStyle::OccludedFill ) ), static_cast<uint32>( sceneMask ) );
}

/**
 * @brief [GPUBatchHighlightMaskTest] 강조 패스는 자기 방식의 비트가 있는 배치만 그리고(대상 없는 배치는 그리기 호출 0), 강조 패스가 아닌 패스는 배치 비트와 무관하게 그린다
 * @details 드로우 루프(`FrameRecorder::drawBatchRound` · `countDrawGroup`)가 이 판정으로 배치를 건너뛴다. 실루엣 두 패스는 단색 · 외곽선 실루엣을 함께 본다.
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

    SW_EXPECT_FALSE( FrameRecorderTestAccess::shouldDrawHighlightBatch( outlinePass, plain ) );
    SW_EXPECT_FALSE( FrameRecorderTestAccess::shouldDrawHighlightBatch( occludedPass, plain ) );
    SW_EXPECT_TRUE( FrameRecorderTestAccess::shouldDrawHighlightBatch( outlinePass, outlined ) );
    SW_EXPECT_FALSE( FrameRecorderTestAccess::shouldDrawHighlightBatch( occludedPass, outlined ) );
    SW_EXPECT_TRUE( FrameRecorderTestAccess::shouldDrawHighlightBatch( occludedPass, silhouette ) );
    SW_EXPECT_FALSE( FrameRecorderTestAccess::shouldDrawHighlightBatch( outlinePass, silhouette ) );
    SW_EXPECT_TRUE( FrameRecorderTestAccess::shouldDrawHighlightBatch( opaquePass, plain ) );
}

SW_TEST_FILE_END()
