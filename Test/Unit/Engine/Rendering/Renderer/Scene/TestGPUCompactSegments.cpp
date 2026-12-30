// GPUCompactSegmentTest — 간접 인자 압축 구간(`GPUScene::collectCompactSegments`)이 함께 그리는 배치만 잇고, 묶음이 구간으로 빈틈없이 나뉠 때만 개수 버퍼로 그리는지 봅니다(nogpu).
#include "pch.h"

#include "Core/Container/span.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Renderer/Scene/GPUSceneTestAccess.h"

SW_TEST_FILE_BEGIN( TestGPUCompactSegments )

using namespace sw;

namespace
{
    /** @brief 같은 버퍼 · 변형의 그릴 수 있는 배치 @p count 개입니다. */
    void makeBatches( uint32 count, vector<GPUMeshBatch>& outListBatch, vector<GPUMeshBatchBinding>& outListBinding )
    {
        outListBatch.assign( count, GPUMeshBatch{} );
        outListBinding.assign( count, GPUMeshBatchBinding{} );
        for ( GPUMeshBatch& batch : outListBatch )
        {
            batch._visibleCapacity   = 1;
            batch._shaderPermutation = 3;
        }
        for ( GPUMeshBatchBinding& binding : outListBinding )
        {
            binding._vertexBuffer = RHIBufferHandle{ 11 };
            binding._indexBuffer  = RHIBufferHandle{ 12 };
        }
    }

    vector<uint32> collectSegments( const vector<GPUMeshBatch>& listBatch, const vector<GPUMeshBatchBinding>& listBinding, uint32 opaqueCount )
    {
        vector<uint32> listSegmentCount;
        GPUSceneTestAccess::collectCompactSegments( vector_reference<const GPUMeshBatch>( listBatch ), vector_reference<const GPUMeshBatchBinding>( listBinding ), opaqueCount, listSegmentCount );
        return listSegmentCount;
    }
} // namespace

/**
 * @brief [GPUCompactSegmentTest] 구간은 상한에서 끊고, 투명 경계 · 변형 · 정점 버퍼 · 그릴 수 없는 배치에서 끊는다. 짧으면 구간이 아니다
 * @details 변이: 상한 · 경계 · 그릴 수 있음 중 하나를 보지 않으면 그 자리의 단언이 진다.
 */
SW_TEST_CASE( GPUCompactSegmentTest, SegmentsJoinOnlyBatchesDrawnTogether )
{
    vector<GPUMeshBatch>        listBatch;
    vector<GPUMeshBatchBinding> listBinding;
    makeBatches( kMaxCompactSegment + 40u, listBatch, listBinding );
    const uint32   opaqueCount = kMaxCompactSegment + 20u;
    vector<uint32> listSegment = collectSegments( listBatch, listBinding, opaqueCount );
    SW_EXPECT_EQUAL( kMaxCompactSegment, listSegment[0] );
    SW_EXPECT_EQUAL( 20u, listSegment[kMaxCompactSegment] ); // 불투명 끝에서 끊긴다
    SW_EXPECT_EQUAL( 20u, listSegment[opaqueCount] );        // 투명

    // 다른 변형 · 다른 정점 버퍼 · 그릴 수 없는 배치가 구간을 끊는다.
    makeBatches( 30, listBatch, listBinding );
    listBatch[5]._shaderPermutation = 4;
    for ( uint32 index = 12; index < 30; ++index )
    {
        listBinding[index]._vertexBuffer = RHIBufferHandle{ 21 };
    }
    listBinding[20]._bDeformRefused = SW_TRUE;
    listBatch[25]._visibleCapacity  = 0;
    listSegment                     = collectSegments( listBatch, listBinding, 30 );
    SW_EXPECT_EQUAL( 5u, listSegment[0] );
    SW_EXPECT_EQUAL( 0u, listSegment[5] ); // 하나뿐이라 구간이 아니다
    SW_EXPECT_EQUAL( 6u, listSegment[6] );
    SW_EXPECT_EQUAL( 8u, listSegment[12] );
    SW_EXPECT_EQUAL( 0u, listSegment[20] );
    SW_EXPECT_EQUAL( 4u, listSegment[21] );
    SW_EXPECT_EQUAL( 4u, listSegment[26] );
}

/**
 * @brief [GPUCompactSegmentTest] 텍스처만 다른 배치는 네이티브 bindless 에서 한 구간, 에뮬 bindless 에서 텍스처마다 한 구간이다
 * @details 변이: 네이티브에서도 텍스처 칸을 채우거나(`GPUMeshBatchBinding::EmulatedMaterialTextureSlots::make`) 에뮬에서 병합 키가 칸을 보지 않으면 어느 한쪽 단언이 진다.
 */
SW_TEST_CASE( GPUCompactSegmentTest, TextureOnlyDifferenceSplitsOnlyEmulatedBindless )
{
    RHITextureSRVIndex arrTextureA[shaderslot::kMaterialTextureCount];
    RHITextureSRVIndex arrTextureB[shaderslot::kMaterialTextureCount];
    for ( uint32 slot = 0; slot < shaderslot::kMaterialTextureCount; ++slot )
    {
        arrTextureA[slot] = kInvalidDescriptorIndex;
        arrTextureB[slot] = kInvalidDescriptorIndex;
    }
    arrTextureA[0] = RHITextureSRVIndex{ 7 };
    arrTextureB[0] = RHITextureSRVIndex{ 8 };

    vector<GPUMeshBatch>        listBatch;
    vector<GPUMeshBatchBinding> listBinding;
    const bool                  arrNativeBindless[] = { true, false };
    for ( const bool bNativeBindless : arrNativeBindless )
    {
        makeBatches( 8, listBatch, listBinding );
        for ( uint32 index = 0; index < 8; ++index )
        {
            listBinding[index]._emulatedMaterialTextures = GPUMeshBatchBinding::EmulatedMaterialTextureSlots::make( index < 4 ? arrTextureA : arrTextureB, bNativeBindless );
        }
        const vector<uint32> listSegment = collectSegments( listBatch, listBinding, 8 );
        const DrawGroupBreak expected = bNativeBindless ? DrawGroupBreak::None : DrawGroupBreak::MaterialTextures;
        SW_EXPECT_TRUE( GPUMeshBatchBinding::findMaterialBindingBreak( listBinding[0], listBinding[4], false ) == expected );
        if ( bNativeBindless )
        {
            SW_EXPECT_EQUAL( 8u, listSegment[0] );
        }
        else
        {
            SW_EXPECT_EQUAL( 4u, listSegment[0] );
            SW_EXPECT_EQUAL( 4u, listSegment[4] );
        }
    }
}

/**
 * @brief [GPUCompactSegmentTest] 머티리얼 버퍼를 읽는 셰이더는 그룹 버퍼와 SRV 가 함께 걸린 배치만 그리고, 읽지 않는 셰이더는 버퍼 없이도 그린다
 * @details 머티리얼 없는 배치를 대신 원소로 그리지 않는다(`FrameGraphExecutor::registerMaterialBuffer`). 변이: SRV 나 버퍼 하나만 보면 반쪽 바인딩 경우가 true 가 된다.
 *          버퍼가 없는 머리는 버퍼가 있는 배치와 묶이지 않아(`findMaterialBindingBreak`) 건너뛰어도 남의 드로우를 함께 버리지 않는다.
 */
SW_TEST_CASE( GPUCompactSegmentTest, MaterialReadingShaderNeedsGroupBuffer )
{
    GPUMeshBatchBinding none{};
    SW_EXPECT_FALSE( none.canDrawWithMaterialSlot( true ) );
    SW_EXPECT_TRUE( none.canDrawWithMaterialSlot( false ) );

    GPUMeshBatchBinding bound{};
    bound._materialBuffer = RHIBufferHandle{ 31 };
    bound._materialSRV    = RHIBufferSRVIndex{ 4 };
    bound._materialCount  = 1;
    SW_EXPECT_TRUE( bound.canDrawWithMaterialSlot( true ) );

    GPUMeshBatchBinding bufferOnly = bound;
    bufferOnly._materialSRV        = kInvalidDescriptorIndex;
    SW_EXPECT_FALSE( bufferOnly.canDrawWithMaterialSlot( true ) );
    GPUMeshBatchBinding srvOnly = bound;
    srvOnly._materialBuffer     = RHIBufferHandle{ 0 };
    SW_EXPECT_FALSE( srvOnly.canDrawWithMaterialSlot( true ) );

    SW_EXPECT_TRUE( GPUMeshBatchBinding::findMaterialBindingBreak( bound, none, false ) == DrawGroupBreak::MaterialBuffer );

    // CB 는 그 슬롯을 거는 셰이더에서만 끊는다
    GPUMeshBatchBinding otherCb = bound;
    otherCb._materialCb         = RHIBufferSRVIndex{ 9 };
    SW_EXPECT_TRUE( GPUMeshBatchBinding::findMaterialBindingBreak( bound, otherCb, false ) == DrawGroupBreak::None );
    SW_EXPECT_TRUE( GPUMeshBatchBinding::findMaterialBindingBreak( bound, otherCb, true ) == DrawGroupBreak::MaterialConstants );
}

/**
 * @brief [GPUCompactSegmentTest] 묶음이 구간 여럿으로 빈틈없이 나뉠 때만 모은 인자로 그린다
 * @details 변이: 구간 머리가 아닌 자리나 구간 중간에서 끝나는 묶음을 받으면 남의 배치를 그린다.
 */
SW_TEST_CASE( GPUCompactSegmentTest, GroupsMustCoverWholeSegments )
{
    vector<uint32> listSegment( 20, 0u );
    listSegment[0] = 8;
    listSegment[8] = 6;
    SW_EXPECT_TRUE( GPUScene::isCompactSegmentSpan( listSegment, 0, 8 ) );
    SW_EXPECT_TRUE( GPUScene::isCompactSegmentSpan( listSegment, 0, 14 ) );
    SW_EXPECT_TRUE( GPUScene::isCompactSegmentSpan( listSegment, 8, 6 ) );
    SW_EXPECT_FALSE( GPUScene::isCompactSegmentSpan( listSegment, 0, 10 ) ); // 구간 중간에서 끝난다
    SW_EXPECT_FALSE( GPUScene::isCompactSegmentSpan( listSegment, 2, 6 ) );  // 머리가 아니다
    SW_EXPECT_FALSE( GPUScene::isCompactSegmentSpan( listSegment, 8, 8 ) );  // 구간 뒤의 배치가 섞였다
    SW_EXPECT_FALSE( GPUScene::isCompactSegmentSpan( listSegment, 0, 0 ) );
}

SW_TEST_FILE_END()
