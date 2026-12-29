/**
 * @file TestVulkanRHIBarrier.cpp
 * @brief Vulkan 배리어 쓰임 표(`VulkanRHIBarrier`)가 모든 상태 쌍에 단계 · 접근 · 레이아웃을 내는지와, 단계 쌍 묶음이 같은 쌍만 합치고 같은 자원의 전이 순서를 지키는지.
 * @details GPU 없이 본다. 내는 일은 기록 람다가 대신한다. 실제 동기화는 검증 층(-rhi-validation)을 켠 Vulkan 시나리오가 본다.
 *          Vulkan 헤더를 포함하므로 Vulkan 백엔드가 꺼진 구성(웹 · 전용 서버)은 이 폴더를 짓지 않는다(Source/Engine/CMakeLists.txt).
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIBarrier.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @struct StagePairBatchTestAccess @brief `VulkanRHIBarrier::StagePairBatch` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StagePairBatchTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) flush( Object& self, Args&&... args )
        {
            return self.flush( std::forward<Args>( args )... );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestVulkanRHIBarrier )

using namespace sw;

namespace
{
    /** @struct VulkanRHIBarrierTestAccess @brief `VulkanRHIBarrier` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VulkanRHIBarrierTestAccess
    {
        static constexpr const utf8* kFindImageUse = "findImageUse";

        static const VulkanRHIBarrier::Use* findImageUse( uint32 layout ) { return test::ReflectedMethod<const VulkanRHIBarrier::Use*( uint32 )>::callStatic<VulkanRHIBarrier>( kFindImageUse, layout ); }
    };

    using Barrier = VulkanRHIBarrier;

    /** @brief 묶음이 낸 호출 하나입니다. 배리어 대신 번호(int)를 담는다. */
    struct EmittedCall
    {
        VkPipelineStageFlags _sourceStages{ 0 };
        VkPipelineStageFlags _destinationStages{ 0 };
        vector<int>          _listBarrier;
    };

    auto makeRecordingBatch( vector<EmittedCall>& listCall )
    {
        return Barrier::makeBatch<int>( [&listCall]( VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages, const int* pBarrier, uint32 count )
        {
            EmittedCall& call       = listCall.emplace_back();
            call._sourceStages      = sourceStages;
            call._destinationStages = destinationStages;
            call._listBarrier.assign( pBarrier, pBarrier + count );
        } );
    }

    Barrier::Transition makePair( VkPipelineStageFlags sourceStages, VkPipelineStageFlags destinationStages )
    {
        return Barrier::Transition{ sourceStages, destinationStages, 0, 0 };
    }

    /** @brief 전이 하나가 규칙을 지키는가 — 두 단계가 있고, 앞 접근은 앞 쓰임의 쓰기만, 뒤 접근은 뒤 쓰임 그대로다. */
    bool isWellFormed( const Barrier::Use& before, const Barrier::Use& after )
    {
        const Barrier::Transition transition    = Barrier::Transition::make( before, after );
        const bool                bStages       = transition._sourceStages != 0 && transition._destinationStages != 0;
        const bool                bSourceWrites = ( transition._sourceAccess & ~Barrier::kWriteAccess ) == 0 && ( transition._sourceAccess & ~before._access ) == 0;
        return bStages && bSourceWrites && transition._destinationAccess == after._access && transition._sourceStages == before._stages && transition._destinationStages == after._stages;
    }

    /** @brief 서로 가릴 수 있는 가짜 핸들입니다. 비디스패치 핸들은 32 비트 대상에서 uint64 라 포인터 캐스트 대신 바이트를 옮긴다. */
    template <typename THandle>
    THandle makeFakeHandle( uint64 value )
    {
        THandle handle{};
        Memory::copy( &handle, &value, sizeof( handle ) < sizeof( value ) ? sizeof( handle ) : sizeof( value ) );
        return handle;
    }
} // namespace

/** @brief [VulkanRHIBarrierTest] 버퍼 상태의 모든 쌍이 단계 · 접근을 낸다. 읽기 상태에서 나가는 전이는 앞 접근이 없다(WAR 는 실행 의존) */
SW_TEST_CASE( VulkanRHIBarrierTest, BufferTableCoversEveryStatePair )
{
    for ( const RHIBufferState before : EnumRange<RHIBufferState>{} )
    {
        for ( const RHIBufferState after : EnumRange<RHIBufferState>{} )
        {
            SW_EXPECT_TRUE( isWellFormed( Barrier::kArrBufferUse[before], Barrier::kArrBufferUse[after] ) );
        }
    }
    const Barrier::Transition readToWrite = Barrier::Transition::make( Barrier::kArrBufferUse[RHIBufferState::ShaderResource], Barrier::kArrBufferUse[RHIBufferState::UnorderedAccess] );
    SW_EXPECT_EQUAL( readToWrite._sourceAccess, 0u );
    const Barrier::Transition writeToRead = Barrier::Transition::make( Barrier::kArrBufferUse[RHIBufferState::UnorderedAccess], Barrier::kArrBufferUse[RHIBufferState::IndirectArgument] );
    SW_EXPECT_EQUAL( writeToRead._sourceAccess, static_cast<VkAccessFlags>( VK_ACCESS_SHADER_WRITE_BIT ) );
    SW_EXPECT_EQUAL( writeToRead._destinationStages, static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT ) );
}

/** @brief [VulkanRHIBarrierTest] 이미지 쓰임의 모든 쌍(뒤 쪽 Undefined 제외)이 단계 · 접근을 내고, 레이아웃은 쓰임마다 하나라 레이아웃으로 쓰임을 되찾는다 */
SW_TEST_CASE( VulkanRHIBarrierTest, ImageTableCoversEveryUsePair )
{
    for ( const Barrier::ImageUseRow& before : Barrier::kArrImageUse )
    {
        SW_EXPECT_TRUE( VulkanRHIBarrierTestAccess::findImageUse( static_cast<uint32>( before._layout ) ) == &before._use );
        for ( const Barrier::ImageUseRow& after : Barrier::kArrImageUse )
        {
            if ( after._layout != VK_IMAGE_LAYOUT_UNDEFINED )
                SW_EXPECT_TRUE( isWellFormed( before._use, after._use ) );
        }
    }
    SW_EXPECT_TRUE( VulkanRHIBarrierTestAccess::findImageUse( static_cast<uint32>( VK_IMAGE_LAYOUT_PREINITIALIZED ) ) == nullptr );

    // 컴퓨트가 쓴 RW 텍스처를 셰이더가 샘플한다(Khronos Synchronization Examples 의 "Dispatch writes into a storage image").
    const Barrier::Transition uavToRead = Barrier::Transition::make( Barrier::requireImageUse( VK_IMAGE_LAYOUT_GENERAL ), Barrier::requireImageUse( VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) );
    SW_EXPECT_EQUAL( uavToRead._sourceAccess, static_cast<VkAccessFlags>( VK_ACCESS_SHADER_WRITE_BIT ) );
    SW_EXPECT_EQUAL( uavToRead._destinationAccess, static_cast<VkAccessFlags>( VK_ACCESS_SHADER_READ_BIT ) );
}

/** @brief [VulkanRHIBarrierTest] 텍스처 상태는 컬러 · 깊이마다 표의 레이아웃으로 간다. 깊이 RW 만 갈 곳이 없다(부르는 쪽이 건너뛴다) */
SW_TEST_CASE( VulkanRHIBarrierTest, TextureStatesMapToTableLayouts )
{
    for ( const RHITextureState state : EnumRange<RHITextureState>{} )
    {
        const Barrier::TextureStateLayout& layout = Barrier::kArrTextureStateLayout[state];
        SW_EXPECT_TRUE( layout._color != VK_IMAGE_LAYOUT_UNDEFINED && VulkanRHIBarrierTestAccess::findImageUse( static_cast<uint32>( layout._color ) ) != nullptr && VulkanRHIBarrierTestAccess::findImageUse( static_cast<uint32>( layout._depth ) ) != nullptr );
        SW_EXPECT_TRUE( ( layout._depth == VK_IMAGE_LAYOUT_UNDEFINED ) == ( state == RHITextureState::UnorderedAccess ) );
    }
    SW_EXPECT_TRUE( Barrier::kArrTextureStateLayout[RHITextureState::UnorderedAccess]._color == VK_IMAGE_LAYOUT_GENERAL );
    SW_EXPECT_TRUE( Barrier::kArrTextureStateLayout[RHITextureState::ShaderResource]._depth == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL );
}

/** @brief [VulkanRHIBarrierTest] 추적하지 않는 버퍼 복사의 쓰임은 Common 밖 모든 상태를 덮고, 뒤 쪽에 TOP_OF_PIPE(모든 단계를 세운다)를 넣지 않는다 */
SW_TEST_CASE( VulkanRHIBarrierTest, AnyBufferUseCoversEveryStateButCommon )
{
    constexpr Barrier::Use kAny = Barrier::makeAnyBufferUse();
    for ( const RHIBufferState state : EnumRange<RHIBufferState>{} )
    {
        if ( state == RHIBufferState::Common )
            continue;
        const Barrier::Use& use = Barrier::kArrBufferUse[state];
        SW_EXPECT_EQUAL( kAny._stages & use._stages, use._stages );
        SW_EXPECT_EQUAL( kAny._access & use._access, use._access );
    }
    SW_EXPECT_EQUAL( kAny._stages & static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT ), 0u );
    // 복사 앞은 앞 쓰임의 쓰기(셰이더 · 전송)만 넘긴다.
    const Barrier::Transition beforeCopy = Barrier::Transition::make( kAny, Barrier::kArrBufferUse[RHIBufferState::CopyDestination] );
    SW_EXPECT_EQUAL( beforeCopy._sourceAccess, static_cast<VkAccessFlags>( VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT ) );
}

/** @brief [VulkanRHIBarrierTest] 앞 앨리어스처럼 앞 쓰임을 모르는 전이는 모든 단계의 쓰기를 기다리고, 뒤 쪽은 새 레이아웃의 쓰임이다 */
SW_TEST_CASE( VulkanRHIBarrierTest, UnknownUseWaitsForEveryWrite )
{
    const Barrier::Transition aliasToColor = Barrier::Transition::make( Barrier::kUnknownUse, Barrier::requireImageUse( VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ) );
    SW_EXPECT_EQUAL( aliasToColor._sourceStages, static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_ALL_COMMANDS_BIT ) );
    SW_EXPECT_EQUAL( aliasToColor._sourceAccess, static_cast<VkAccessFlags>( VK_ACCESS_MEMORY_WRITE_BIT ) );
    SW_EXPECT_EQUAL( aliasToColor._destinationStages, Barrier::kColorAttachment._stages );
    SW_EXPECT_EQUAL( aliasToColor._destinationAccess, Barrier::kColorAttachment._access );
}

/**
 * @brief [VulkanRHIBarrierTest] UAV 장벽(상태가 그대로인 쓰기 → 쓰기 · 읽기)은 UAV 상태 줄과 같은 쓰임이라 픽셀 셰이더의 UAV 쓰기도 기다린다
 * @details 변이: 장벽 쓰임을 컴퓨트 단계만으로 줄이면 앞 단계에 FRAGMENT 가 빠져 첫 단언이 진다(픽셀 셰이더 UAV 쓰기 뒤의 장벽이 가시성을 보장하지 못했다).
 */
SW_TEST_CASE( VulkanRHIBarrierTest, UAVBarrierCoversPixelShaderWrites )
{
    const Barrier::Transition uavToUAV = Barrier::Transition::make( Barrier::kUnorderedAccess, Barrier::kUnorderedAccess );
    SW_EXPECT_EQUAL( uavToUAV._sourceStages & static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT ),
                     static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT ) );
    SW_EXPECT_EQUAL( uavToUAV._sourceStages, Barrier::kArrBufferUse[RHIBufferState::UnorderedAccess]._stages );
    SW_EXPECT_EQUAL( uavToUAV._sourceAccess, static_cast<VkAccessFlags>( VK_ACCESS_SHADER_WRITE_BIT ) );
    SW_EXPECT_EQUAL( Barrier::requireImageUse( VK_IMAGE_LAYOUT_GENERAL )._stages, uavToUAV._destinationStages );
}

/** @brief [VulkanRHIBarrierTest] 묶음은 단계 쌍이 같은 배리어만 한 호출로 합치고, 쌍은 처음 나온 차례로 낸다 */
SW_TEST_CASE( VulkanRHIBarrierTest, BatchMergesOnlySameStagePair )
{
    vector<EmittedCall> listCall;
    const int           arrResource[4]{};
    {
        auto batch = makeRecordingBatch( listCall );
        batch.add( &arrResource[0], Barrier::kWholeResource, makePair( VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT ), 0 );
        batch.add( &arrResource[1], Barrier::kWholeResource, makePair( VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT ), 1 );
        batch.add( &arrResource[2], Barrier::kWholeResource, makePair( VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT ), 2 );
        batch.add( &arrResource[3], Barrier::kWholeResource, makePair( VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT ), 3 );
    } // 소멸이 남은 것을 낸다
    SW_REQUIRE_EQUAL( listCall.size(), static_cast<size_t>( 3 ) );
    SW_EXPECT_EQUAL( listCall[0]._sourceStages, static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT ) );
    SW_EXPECT_EQUAL( listCall[0]._destinationStages, static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT ) );
    SW_REQUIRE_EQUAL( listCall[0]._listBarrier.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listCall[0]._listBarrier[0], 0 );
    SW_EXPECT_EQUAL( listCall[0]._listBarrier[1], 2 );
    SW_REQUIRE_EQUAL( listCall[1]._listBarrier.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( listCall[1]._listBarrier[0], 1 );
    SW_EXPECT_EQUAL( listCall[2]._destinationStages, static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_VERTEX_SHADER_BIT ) );
}

/** @brief [VulkanRHIBarrierTest] 같은 자원이 다시 오면 먼저 모은 것을 낸다 — 다른 쌍으로 나뉘어도 그 자원의 두 전이가 차례대로 나간다 */
SW_TEST_CASE( VulkanRHIBarrierTest, BatchKeepsOrderOfSameResource )
{
    vector<EmittedCall> listCall;
    const int           arrResource[2]{};
    {
        auto batch = makeRecordingBatch( listCall );
        batch.add( &arrResource[1], Barrier::kWholeResource, makePair( VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT ), 10 );
        batch.add( &arrResource[0], Barrier::kWholeResource, makePair( VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT ), 0 );
        // 자원 0 의 두 번째 전이 — 쌍이 첫 원소(10)와 같아 그 무리에 들면 자원 0 의 첫 전이보다 먼저 나간다.
        batch.add( &arrResource[0], Barrier::kWholeResource, makePair( VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT ), 1 );
    }
    SW_REQUIRE_EQUAL( listCall.size(), static_cast<size_t>( 3 ) );
    SW_EXPECT_EQUAL( listCall[0]._listBarrier[0], 10 );
    SW_EXPECT_EQUAL( listCall[1]._listBarrier[0], 0 );
    SW_EXPECT_EQUAL( listCall[2]._listBarrier[0], 1 );
}

/** @brief [VulkanRHIBarrierTest] 한 자원의 서로 다른 서브리소스는 한 무리에 들고, 전체와 일부는 겹쳐 먼저 낸다. 칸이 차면 낸다 */
SW_TEST_CASE( VulkanRHIBarrierTest, BatchSubresourceOverlapAndCapacity )
{
    vector<EmittedCall>       listCall;
    const int                 resource{};
    const Barrier::Transition pair = makePair( VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT );
    {
        auto batch = makeRecordingBatch( listCall );
        batch.add( &resource, 0, pair, 0 );
        batch.add( &resource, 1, pair, 1 );
        StagePairBatchTestAccess::flush( batch );
        SW_REQUIRE_EQUAL( listCall.size(), static_cast<size_t>( 1 ) );
        SW_EXPECT_EQUAL( listCall[0]._listBarrier.size(), static_cast<size_t>( 2 ) );

        batch.add( &resource, 2, pair, 2 );
        batch.add( &resource, Barrier::kWholeResource, pair, 3 );
        SW_EXPECT_EQUAL( listCall.size(), static_cast<size_t>( 2 ) ); // 전체가 오며 서브리소스 2 를 먼저 냈다
        StagePairBatchTestAccess::flush( batch );

        const int arrOther[Barrier::kBatchCapacity + 1]{};
        listCall.clear();
        for ( const int& other : arrOther )
        {
            batch.add( &other, Barrier::kWholeResource, pair, 0 );
        }
    }
    SW_REQUIRE_EQUAL( listCall.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( listCall[0]._listBarrier.size(), static_cast<size_t>( Barrier::kBatchCapacity ) );
    SW_EXPECT_EQUAL( listCall[1]._listBarrier.size(), static_cast<size_t>( 1 ) );
}

/**
 * @brief [VulkanRHIBarrierTest] 복사 큐 release 와 그래픽스 큐 acquire 는 레이아웃 · 패밀리 · 범위가 같고, 무시되는 쪽 접근은 0 이며, release 단계는 전송 전용 큐가 받는 것뿐이다
 * @details 명세 "Queue Family Ownership Transfer". 변이: acquire 가 release 와 다른 새 레이아웃을 적으면 레이아웃 줄이, release 의 뒤 단계에 셰이더 단계를 넣으면 전송 큐 단계 줄이 진다.
 */
SW_TEST_CASE( VulkanRHIBarrierTest, QueueTransferReleaseAndAcquireMatch )
{
    constexpr uint32                    kCopyFamily     = 2;
    constexpr uint32                    kGraphicsFamily = 0;
    const VkImage                       image           = makeFakeHandle<VkImage>( 0x10 );
    const Barrier::QueueTransferBarrier release         = Barrier::makeImageRelease( image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT,
                                                                                     kCopyFamily, kGraphicsFamily );
    const Barrier::QueueTransferBarrier acquire         = Barrier::makeImageAcquire( image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT,
                                                                                     kCopyFamily, kGraphicsFamily );

    for ( const Barrier::QueueTransferBarrier* pSide : { &release, &acquire } )
    {
        SW_EXPECT_EQUAL( pSide->_barrier.srcQueueFamilyIndex, kCopyFamily );
        SW_EXPECT_EQUAL( pSide->_barrier.dstQueueFamilyIndex, kGraphicsFamily );
        SW_EXPECT_TRUE( pSide->_barrier.oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL );
        SW_EXPECT_TRUE( pSide->_barrier.newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
        SW_EXPECT_TRUE( pSide->_barrier.image == image );
        SW_EXPECT_EQUAL( pSide->_barrier.subresourceRange.levelCount, static_cast<uint32>( VK_REMAINING_MIP_LEVELS ) );
        SW_EXPECT_EQUAL( pSide->_barrier.subresourceRange.layerCount, static_cast<uint32>( VK_REMAINING_ARRAY_LAYERS ) );
    }
    // release 는 복사의 쓰기를 넘기고 뒤 접근은 없다. acquire 는 앞 접근 없이 셰이더 읽기에 보인다.
    SW_EXPECT_EQUAL( release._barrier.srcAccessMask, static_cast<VkAccessFlags>( VK_ACCESS_TRANSFER_WRITE_BIT ) );
    SW_EXPECT_EQUAL( release._barrier.dstAccessMask, 0u );
    SW_EXPECT_EQUAL( acquire._barrier.srcAccessMask, 0u );
    SW_EXPECT_EQUAL( acquire._barrier.dstAccessMask, static_cast<VkAccessFlags>( VK_ACCESS_SHADER_READ_BIT ) );
    // 전송 전용 큐가 받는 단계만 release 에 적는다. acquire 의 뒤 범위는 한 큐 업로드가 복사 뒤에 내던 전이와 같다.
    constexpr VkPipelineStageFlags kTransferQueueStages = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    SW_EXPECT_EQUAL( ( release._sourceStages | release._destinationStages ) & ~kTransferQueueStages, 0u );
    SW_EXPECT_EQUAL( acquire._destinationStages, Barrier::requireImageUse( VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL )._stages );
}

/**
 * @brief [VulkanRHIBarrierTest] acquire 배치는 복사 타임라인을 ALL_COMMANDS 에서 기다리고, 쌓인 acquire 버퍼를 받은 차례로 내며, acquire 타임라인에 같은 값을 신호한다
 * @details 값 수는 세마포어 수와 같다(VUID-VkSubmitInfo-pNext-03240 · 03241). 변이: 두 세마포어를 바꿔 적으면 대기 · 신호 줄이, 버퍼 수를 하나로 두면 개수 줄이 진다.
 */
SW_TEST_CASE( VulkanRHIBarrierTest, QueueAcquireSubmitWaitsCopyAndSignalsAcquire )
{
    const vector<VkCommandBuffer>     listAcquire{ makeFakeHandle<VkCommandBuffer>( 1 ), makeFakeHandle<VkCommandBuffer>( 2 ) };
    const VkSemaphore                 copyTimeline    = makeFakeHandle<VkSemaphore>( 0x100 );
    const VkSemaphore                 acquireTimeline = makeFakeHandle<VkSemaphore>( 0x200 );
    const Barrier::QueueAcquireSubmit acquire{ listAcquire, copyTimeline, acquireTimeline, 7 };

    const VkSubmitInfo& submit = acquire._submit;
    SW_EXPECT_TRUE( submit.pNext == &acquire._timeline );
    SW_REQUIRE_EQUAL( submit.waitSemaphoreCount, 1u );
    SW_EXPECT_TRUE( submit.pWaitSemaphores[0] == copyTimeline );
    SW_EXPECT_EQUAL( submit.pWaitDstStageMask[0], static_cast<VkPipelineStageFlags>( VK_PIPELINE_STAGE_ALL_COMMANDS_BIT ) );
    SW_REQUIRE_EQUAL( submit.commandBufferCount, 2u );
    SW_EXPECT_TRUE( submit.pCommandBuffers[0] == listAcquire[0] && submit.pCommandBuffers[1] == listAcquire[1] );
    SW_REQUIRE_EQUAL( submit.signalSemaphoreCount, 1u );
    SW_EXPECT_TRUE( submit.pSignalSemaphores[0] == acquireTimeline );

    const VkTimelineSemaphoreSubmitInfo& timeline = acquire._timeline;
    SW_EXPECT_EQUAL( timeline.waitSemaphoreValueCount, submit.waitSemaphoreCount );
    SW_EXPECT_EQUAL( timeline.signalSemaphoreValueCount, submit.signalSemaphoreCount );
    SW_EXPECT_TRUE( timeline.pWaitSemaphoreValues[0] == 7u );
    SW_EXPECT_TRUE( timeline.pSignalSemaphoreValues[0] == 7u );
}

SW_TEST_FILE_END()
