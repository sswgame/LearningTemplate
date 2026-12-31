/**
 * @file TestRHIBackendRelease.cpp
 * @brief 네 백엔드가 함께 쓰는 보조 자료구조(`RHI/Backend`) 테스트 — 해제 큐의 지연과 펜스, bindless 등록표의 주인별 해제, 핸들 표의 세대 무효화, 셰이더 요청 해석, 상수 버퍼 링 거울, 추적 상태 전이입니다.
 */
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessReadSlot.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessRegistry.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIConstantBufferMirror.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIDescriptorRingMirror.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIReleaseQueue.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITrackedState.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequestTestAccess.h"

namespace sw
{
    /** @struct RHISubresourceRangeTestAccess @brief `RHISubresourceRange` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RHISubresourceRangeTestAccess
    {
        static constexpr RHISubresourceRange makeSingle( uint16 mip, uint16 slice ) { return RHISubresourceRange{ mip, 1u, slice, 1u }; }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestRHIBackendRelease )

using namespace sw;

/**
 * @brief [RHIReleaseQueueTest] `abandonAll` 은 펜스와 무관하게 남은 해제를 모두 부른다
 */
SW_TEST_CASE( RHIReleaseQueueTest, AbandonAllReleasesEverything )
{
    RHIReleaseQueue            queue;
    int32                      releaseCount{ 0 };
    RHIResourceReleaseDelegate releaseDel = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [&releaseCount]()
    { ++releaseCount; } );

    queue.enqueueGPURelease( releaseDel, 7 );
    queue.enqueueGPURelease( releaseDel, 9 );
    SW_EXPECT_EQUAL( 2u, queue.getPendingReleaseCount() );

    queue.abandonAll();
    SW_EXPECT_EQUAL( 2, releaseCount );
    SW_EXPECT_EQUAL( 0u, queue.getPendingReleaseCount() );
}

/**
 * @brief [RHIReleaseQueueTest] 통지는 펜스가 지나면 `Completed`, 그 전에 버리면 `Abandoned` 를 받고, 해제는 어느 쪽이든 놓인다
 * @details 변이: 통지와 해제를 한 채널로 되돌리거나 `abandonAll` 이 `Completed` 를 보내면 둘째 묶음이 진다(끝나지 않은 일을 끝났다고 알린다).
 */
SW_TEST_CASE( RHIReleaseQueueTest, CompletionIsAbandonedWhenFlushedWithoutWaiting )
{
    RHIReleaseQueue            queue;
    vector<RHIFrameCompletion> listResult;
    int32                      releaseCount{ 0 };
    RHIFrameCompletionDelegate completionDel = SW_DELEGATE_LAMBDA( RHIFrameCompletionDelegate, [&listResult]( RHIFrameCompletion result )
    { listResult.push_back( result ); } );
    RHIResourceReleaseDelegate releaseDel    = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [&releaseCount]()
    { ++releaseCount; } );

    queue.enqueueCompletion( completionDel, 3 );
    queue.enqueueCompletion( completionDel, 5 );
    queue.enqueueGPURelease( releaseDel, 5 );
    SW_EXPECT_EQUAL( 3u, queue.getPendingReleaseCount() );

    queue.releaseCompleted( 3 );
    SW_REQUIRE_EQUAL( listResult.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_TRUE( listResult[0] == RHIFrameCompletion::Completed );
    SW_EXPECT_EQUAL( 0, releaseCount );

    queue.abandonAll();
    SW_REQUIRE_EQUAL( listResult.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_TRUE( listResult[1] == RHIFrameCompletion::Abandoned );
    SW_EXPECT_EQUAL( 1, releaseCount );
    SW_EXPECT_EQUAL( 0u, queue.getPendingReleaseCount() );
}

/**
 * @brief [RHIReleaseQueueTest] 대기를 확인한 비우기(`releaseAllCompleted`)는 남은 통지를 `Completed` 로, 같은 펜스의 통지를 해제보다 먼저 부른다
 * @details 변이: 해제를 먼저 부르면 같은 프레임에 놓인 되읽기 버퍼를 놓은 뒤에 읽는다 — 순서 단언이 진다.
 */
SW_TEST_CASE( RHIReleaseQueueTest, ReleaseAllCompletedNotifiesBeforeReleasing )
{
    RHIReleaseQueue queue;
    vector<int32>   listOrder;
    queue.enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [&listOrder]()
    { listOrder.push_back( 2 ); } ),
                             9 );
    queue.enqueueCompletion( SW_DELEGATE_LAMBDA( RHIFrameCompletionDelegate, [&listOrder]( RHIFrameCompletion result )
    { listOrder.push_back( result == RHIFrameCompletion::Completed ? 1 : -1 ); } ),
                             9 );

    queue.releaseAllCompleted();
    SW_REQUIRE_EQUAL( listOrder.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_EQUAL( 1, listOrder[0] );
    SW_EXPECT_EQUAL( 2, listOrder[1] );
}

/**
 * @brief [RHIReleaseQueueTest] GPU 펜스가 그 값에 닿기 전에는 해제하지 않는다
 */
SW_TEST_CASE( RHIReleaseQueueTest, GPUFenceRelease )
{
    RHIReleaseQueue            queue;
    bool                       bDestroyed{ false };
    RHIResourceReleaseDelegate releaseDel = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [&bDestroyed]()
    { bDestroyed = true; } );

    queue.enqueueGPURelease( releaseDel, 4 );
    SW_EXPECT_EQUAL( 1u, queue.getPendingReleaseCount() );
    queue.releaseCompleted( 3 );
    SW_EXPECT_FALSE( bDestroyed );
    queue.releaseCompleted( 4 );
    SW_EXPECT_TRUE( bDestroyed );
    SW_EXPECT_EQUAL( 0u, queue.getPendingReleaseCount() );
}

/**
 * @brief [RHIReleaseQueueTest] 두 스레드가 releaseCompleted 를 동시에 불러도 콜백이 한 번씩만 돈다
 * @details DX12 는 렌더 스레드의 endFrame 과 리소스를 만드는 스레드의 업로드 펜스 대기가 둘 다 releaseCompleted 를 부른다.
 *          스크래치 목록을 잠금 없이 바꾸던 때는 두 tick 이 같은 벡터를 동시에 만졌다.
 */
SW_TEST_CASE( RHIReleaseQueueTest, ConcurrentTicksRunEachCallbackOnce )
{
    constexpr uint32 kCount = 2000;
    RHIReleaseQueue  queue;
    atomic<uint32>   calledCount{ 0 };
    for ( uint32 index = 0; index < kCount; ++index )
    {
        RHIResourceReleaseDelegate releaseDel = SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [&calledCount]()
        { calledCount.fetch_add( 1u, std::memory_order_relaxed ); } );
        queue.enqueueGPURelease( releaseDel, index );
    }
    thread otherThread( ThreadTestAccess::getKey(), "TestWorker", [&queue]()
    {
        for ( uint32 index = 0; index < kCount; ++index )
        {
            queue.releaseCompleted( index );
        }
    } );
    for ( uint32 index = 0; index < kCount; ++index )
    {
        queue.releaseCompleted( index );
    }
    otherThread.join();
    SW_EXPECT_EQUAL( kCount, calledCount.load() );
    SW_EXPECT_EQUAL( 0u, queue.getPendingReleaseCount() );
}

/**
 * @brief [RHIBindlessRegistryTest] 펜스 뒤 재사용 칸은 finishRelease 전에는 다시 나가지 않고, 이중 해제 · 상한 초과는 거절한다
 */
SW_TEST_CASE( RHIBindlessRegistryTest, DefersReuseAndRejectsDoubleRelease )
{
    // 번호는 정수에서 암시로 만들어지지 않는다 — 슬롯 · 개수를 번호 자리에 넘기면 컴파일되지 않는다.
    static_assert( std::is_convertible_v<uint32, RHIDescriptorIndex> == false && std::is_convertible_v<RHIDescriptorIndex, uint32> );
    static_assert( std::is_constructible_v<RHITextureSRVIndex, RHIBufferSRVIndex> == false && std::is_constructible_v<RHIBufferSRVIndex, RHIUnorderedAccessIndex> == false );
    static_assert( std::is_convertible_v<RHIDescriptorIndex, RHITextureSRVIndex> == false && std::is_convertible_v<RHIInvalidDescriptorIndex, RHITextureSRVIndex> );
    static_assert( sizeof( RHIDescriptorIndex ) == sizeof( uint32 ) && std::is_trivially_copyable_v<RHIDescriptorIndex> );
    RHIBindlessRegistry<RHIBufferHandle, RHIBindlessBufferOwnerOf> registry( 2 );
    const RHIDescriptorIndex                                       first  = registry.allocate( RHIBufferHandle{ 11 } );
    const RHIDescriptorIndex                                       second = registry.allocate( RHIBufferHandle{ 22 } );
    SW_EXPECT_EQUAL( 0u, first );
    SW_EXPECT_EQUAL( 1u, second );
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, registry.allocate( RHIBufferHandle{ 33 } ) ); // 상한
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, registry.allocate( RHIBufferHandle{ 0 } ) );  // 빈 값

    SW_EXPECT_TRUE( registry.release( first, RHIBindlessReuse::AfterFence ) );
    SW_EXPECT_FALSE( registry.isLive( first ) );
    SW_EXPECT_FALSE( registry.release( first, RHIBindlessReuse::AfterFence ) );             // 이중 해제
    SW_EXPECT_EQUAL( kInvalidDescriptorIndex, registry.allocate( RHIBufferHandle{ 44 } ) ); // 대기 칸은 아직 나가지 않는다
    registry.finishRelease( first );
    SW_EXPECT_EQUAL( first, registry.allocate( RHIBufferHandle{ 44 } ) );
    SW_EXPECT_EQUAL( RHIBufferHandle{ 44 }, registry.get( first ) );

    SW_EXPECT_TRUE( registry.release( second, RHIBindlessReuse::Immediately ) );
    SW_EXPECT_EQUAL( second, registry.allocate( RHIBufferHandle{ 55 } ) );

    uint32 releasedCount{ 0 };
    registry.unregisterBuffer( RHIBindlessReuse::Immediately, RHIBufferHandle{ 55 }, [&releasedCount]( RHIDescriptorIndex )
    { ++releasedCount; } );
    SW_EXPECT_EQUAL( 1u, releasedCount );
    SW_EXPECT_FALSE( registry.isLive( second ) );
}

namespace
{
    /** @brief 버퍼 · 텍스처 어느 쪽이든 주인으로 드는 칸(DX12 · GL 의 SRV/UAV 기록과 같은 모양)입니다. */
    struct TestBindlessRecord
    {
        RHIBufferHandle  _buffer{ 0 };
        RHITextureHandle _texture{ 0 };

        bool             operator==( const TestBindlessRecord& other ) const { return _buffer == other._buffer && _texture == other._texture; }
        RHIBindlessOwner getBindlessOwner() const { return RHIBindlessOwner{ _buffer, _texture }; }
    };
} // namespace

/**
 * @brief [RHIBindlessRegistryTest] 자원을 부수면 그 자원의 번호만 놓는다 — 같은 값의 다른 종류 핸들 · 낱개 해제 뒤의 번호 · 펜스 대기 칸을 건드리지 않는다
 */
SW_TEST_CASE( RHIBindlessRegistryTest, ReleasesOnlyOwnerIndices )
{
    RHIBindlessRegistry<TestBindlessRecord> registry;
    const RHIDescriptorIndex                bufferA  = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 7 }, RHITextureHandle{ 0 } } );
    const RHIDescriptorIndex                textureA = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 0 }, RHITextureHandle{ 7 } } ); // 버퍼 7 과 값이 같은 텍스처 7
    const RHIDescriptorIndex                bufferB  = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 7 }, RHITextureHandle{ 0 } } );
    const RHIDescriptorIndex                bufferC  = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 7 }, RHITextureHandle{ 0 } } );
    // 낱개 해제(unregister)는 주인 목록에서도 빠진다 — 뒤의 파괴가 같은 번호를 두 번 놓지 않는다.
    SW_EXPECT_TRUE( registry.release( bufferB, RHIBindlessReuse::AfterFence ) );
    registry.finishRelease( bufferB );
    const RHIDescriptorIndex reusedB = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 10 }, RHITextureHandle{ 0 } } );
    SW_EXPECT_EQUAL( bufferB, reusedB );

    vector<RHIDescriptorIndex> listReleased;
    registry.unregisterBuffer( RHIBindlessReuse::AfterFence, RHIBufferHandle{ 7 }, [&listReleased]( RHIDescriptorIndex index )
    { listReleased.push_back( index ); } );
    SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listReleased.size() );
    SW_EXPECT_TRUE( ( listReleased[0] == bufferA && listReleased[1] == bufferC ) || ( listReleased[0] == bufferC && listReleased[1] == bufferA ) );
    SW_EXPECT_FALSE( registry.isLive( bufferA ) );
    SW_EXPECT_FALSE( registry.isLive( bufferC ) );
    SW_EXPECT_TRUE( registry.isLive( textureA ) );
    SW_EXPECT_TRUE( registry.isLive( reusedB ) );

    // 두 번째 파괴 · 모르는 주인 · 빈 핸들은 아무것도 놓지 않는다.
    uint32     extraCount{ 0 };
    const auto countExtra = [&extraCount]( RHIDescriptorIndex )
    { ++extraCount; };
    registry.unregisterBuffer( RHIBindlessReuse::AfterFence, RHIBufferHandle{ 7 }, countExtra );
    registry.unregisterBuffer( RHIBindlessReuse::AfterFence, RHIBufferHandle{ 99 }, countExtra );
    registry.unregisterTexture( RHIBindlessReuse::AfterFence, RHITextureHandle{ 0 }, countExtra );
    SW_EXPECT_EQUAL( 0u, extraCount );

    // 펜스 뒤 번호를 다시 낸 새 자원은 옛 주인의 목록에 남지 않는다.
    registry.finishRelease( bufferA );
    const RHIDescriptorIndex reused = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 8 }, RHITextureHandle{ 0 } } );
    SW_EXPECT_EQUAL( bufferA, reused );
    registry.unregisterBuffer( RHIBindlessReuse::AfterFence, RHIBufferHandle{ 7 }, countExtra );
    SW_EXPECT_EQUAL( 0u, extraCount );
    SW_EXPECT_TRUE( registry.isLive( reused ) );

    registry.unregisterTexture( RHIBindlessReuse::Immediately, RHITextureHandle{ 7 }, countExtra );
    SW_EXPECT_EQUAL( 1u, extraCount );
    SW_EXPECT_FALSE( registry.isLive( textureA ) );

    // 비운 표의 주인 목록에는 남은 번호가 없다 — 같은 번호를 다시 받은 새 주인은 옛 주인의 파괴에 놓이지 않는다.
    registry.clear();
    const RHIDescriptorIndex fresh = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 11 }, RHITextureHandle{ 0 } } );
    SW_EXPECT_EQUAL( reused, fresh );
    registry.unregisterBuffer( RHIBindlessReuse::AfterFence, RHIBufferHandle{ 8 }, countExtra );
    SW_EXPECT_EQUAL( 1u, extraCount );
    SW_EXPECT_TRUE( registry.isLive( fresh ) );
}

/**
 * @brief [RHIBindlessRegistryTest] 점유는 주인 종류별로 산 칸과 최고 수를 센다. 다시 묶기는 수를 늘리지 않고, 해제 대기 칸은 산 칸이 아니며, 비우면 0 이다
 */
SW_TEST_CASE( RHIBindlessRegistryTest, OccupancyCountsLiveAndPeakPerOwnerType )
{
    RHIBindlessRegistry<TestBindlessRecord> registry;
    const RHIDescriptorIndex                buffer   = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 1 }, RHITextureHandle{ 0 } } );
    const RHIDescriptorIndex                textureA = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 0 }, RHITextureHandle{ 2 } } );
    const RHIDescriptorIndex                textureB = registry.allocate( TestBindlessRecord{ RHIBufferHandle{ 0 }, RHITextureHandle{ 3 } } );
    SW_EXPECT_EQUAL( 2u, registry.getOccupancy()._texture._live );
    SW_EXPECT_EQUAL( 1u, registry.getOccupancy()._buffer._live );

    SW_EXPECT_TRUE( registry.rebind( textureA, TestBindlessRecord{ RHIBufferHandle{ 0 }, RHITextureHandle{ 4 } } ) );
    SW_EXPECT_EQUAL( 2u, registry.getOccupancy()._texture._live );

    SW_EXPECT_TRUE( registry.release( textureB, RHIBindlessReuse::AfterFence ) );
    SW_EXPECT_FALSE( registry.release( textureB, RHIBindlessReuse::AfterFence ) ); // 이중 해제는 수를 바꾸지 않는다
    SW_EXPECT_TRUE( registry.release( buffer, RHIBindlessReuse::Immediately ) );
    SW_EXPECT_EQUAL( 1u, registry.getOccupancy()._texture._live );
    SW_EXPECT_EQUAL( 2u, registry.getOccupancy()._texture._peak );
    SW_EXPECT_EQUAL( 0u, registry.getOccupancy()._buffer._live );
    SW_EXPECT_EQUAL( 1u, registry.getOccupancy()._buffer._peak );

    registry.clear();
    SW_EXPECT_EQUAL( 0u, registry.getOccupancy()._texture._live );
    SW_EXPECT_EQUAL( 0u, registry.getOccupancy()._texture._peak );
}

/**
 * @brief [RHIBindlessRegistryTest] 다시 묶기는 번호를 그대로 두고 값과 주인을 옮긴다 — 새 주인의 목록에 오르고 옛 주인의 목록에서 빠진다(감사 R-6)
 * @details 예전엔 밉이 오를 때마다 새 텍스처가 새 번호를 받아 그 번호를 쥔 모든 머티리얼이 다시 묶였다.
 */
SW_TEST_CASE( RHIBindlessRegistryTest, RebindKeepsIndexAndMovesOwner )
{
    RHIBindlessRegistry<RHITextureHandle, RHIBindlessTextureOwnerOf> registry;
    const RHIDescriptorIndex                                         index = registry.allocate( RHITextureHandle{ 5 } );
    RHITextureHandle                                                 previous{ 0 };
    SW_EXPECT_TRUE( registry.rebind( index, RHITextureHandle{ 6 }, &previous ) );
    SW_EXPECT_EQUAL( RHITextureHandle{ 5 }, previous );
    SW_EXPECT_EQUAL( RHITextureHandle{ 6 }, registry.get( index ) );

    SW_EXPECT_FALSE( registry.rebind( index, RHITextureHandle{ 0 } ) );                            // 빈 값
    SW_EXPECT_FALSE( registry.rebind( RHIDescriptorIndex{ index + 1u }, RHITextureHandle{ 7 } ) ); // 산 칸이 아니다
    SW_EXPECT_TRUE( registry.release( index, RHIBindlessReuse::AfterFence ) );
    SW_EXPECT_FALSE( registry.rebind( index, RHITextureHandle{ 7 } ) ); // 해제 대기 칸
}

/**
 * @brief [RHIBindlessRegistryTest] 다시 묶은 뒤 옛 텍스처를 부숴도 번호는 산다 — 옛 주인의 목록에 그 번호가 없다
 */
SW_TEST_CASE( RHIBindlessRegistryTest, DestroyOfPreviousOwnerKeepsReboundIndex )
{
    RHIBindlessRegistry<RHITextureHandle, RHIBindlessTextureOwnerOf> registry;
    const RHIDescriptorIndex                                         index = registry.allocate( RHITextureHandle{ 5 } );
    SW_REQUIRE_TRUE( registry.rebind( index, RHITextureHandle{ 6 } ) );
    uint32 releasedCount{ 0 };
    registry.unregisterTexture( RHIBindlessReuse::AfterFence, RHITextureHandle{ 5 }, [&releasedCount]( RHIDescriptorIndex )
    { ++releasedCount; } );
    SW_EXPECT_EQUAL( 0u, releasedCount );
    SW_EXPECT_TRUE( registry.isLive( index ) );
    registry.unregisterTexture( RHIBindlessReuse::AfterFence, RHITextureHandle{ 6 }, [&releasedCount]( RHIDescriptorIndex )
    { ++releasedCount; } );
    SW_EXPECT_EQUAL( 1u, releasedCount );
    SW_EXPECT_FALSE( registry.isLive( index ) );
}

/**
 * @brief [RHIBindlessRegistryTest] 예약해 살린 번호(빌린 칸)는 가리키는 텍스처를 부숴도 놓이지 않는다 — 번호를 받은 쪽(텍스처 캐시)이 `release` 로만 놓는다
 * @details 변이: `store` 가 빌린 칸도 주인 목록에 올리면 로드 중 텍스처를 부술 때 그 텍스처를 가리키던 예약 번호가 모두 풀려 다른 자원에 다시 나간다.
 */
SW_TEST_CASE( RHIBindlessRegistryTest, BorrowedIndexSurvivesTargetDestroy )
{
    RHIBindlessRegistry<RHITextureHandle, RHIBindlessTextureOwnerOf> registry;
    const RHIDescriptorIndex                                         index = registry.reserveIndex();
    SW_REQUIRE_TRUE( registry.assign( index, RHITextureHandle{ 5 }, RHIBindlessLink::Borrowed ) );
    uint32 releasedCount{ 0 };
    registry.unregisterTexture( RHIBindlessReuse::AfterFence, RHITextureHandle{ 5 }, [&releasedCount]( RHIDescriptorIndex )
    { ++releasedCount; } );
    SW_EXPECT_EQUAL( 0u, releasedCount );
    SW_EXPECT_TRUE( registry.isLive( index ) );

    SW_REQUIRE_TRUE( registry.rebind( index, RHITextureHandle{ 6 } ) ); // 진짜 텍스처로 옮겨도 빌린 칸이다
    registry.unregisterTexture( RHIBindlessReuse::AfterFence, RHITextureHandle{ 6 }, [&releasedCount]( RHIDescriptorIndex )
    { ++releasedCount; } );
    SW_EXPECT_EQUAL( 0u, releasedCount );
    SW_EXPECT_TRUE( registry.isLive( index ) );
    SW_EXPECT_TRUE( registry.release( index, RHIBindlessReuse::AfterFence ) );
}

/**
 * @brief [BindlessReadSlotTest] 놓은 번호는 살아 있지 않고, 종류(텍스처 · 버퍼)가 다르면 살아 있지 않다 — 진단이 락 없이 이 칸만 본다
 */
SW_TEST_CASE( BindlessReadSlotTest, RetiredIndexIsNotLive )
{
    RHIBindlessReadSlot slot;
    SW_EXPECT_FALSE( slot.isLive( RHIViewableType::Texture ) );
    slot.publish( RHIBindlessReadRegistry::ShaderResource, 0, 0x1000u, 0, true );
    SW_EXPECT_TRUE( slot.isLive( RHIViewableType::Texture ) );
    SW_EXPECT_FALSE( slot.isLive( RHIViewableType::Buffer ) );
    slot.retire();
    SW_EXPECT_FALSE( slot.isLive( RHIViewableType::Texture ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0x1000u ), slot.getOfflineView() ); // 값은 남는다 — 펜스까지 산 디스크립터다

    slot.publish( RHIBindlessReadRegistry::UnorderedAccess, 0x2000u, 0, 0, false );
    SW_EXPECT_FALSE( slot.isLive( RHIViewableType::Buffer ) ); // UAV 표의 번호는 SRV 생존이 아니다
    SW_EXPECT_TRUE( slot.isLiveIn( RHIBindlessReadRegistry::UnorderedAccess ) );
}

/**
 * @brief [RHIDescriptorRingMirrorTest] 다시 쓴 번호는 슬롯마다 한 번, 그 슬롯의 차례에만 쓰인다 — 같은 번호를 거듭 예약해도 한 번이다(감사 R-6)
 */
SW_TEST_CASE( RHIDescriptorRingMirrorTest, RewriteReachesEverySlotOnce )
{
    RHIDescriptorRingMirror mirror;
    mirror.recordRewrite( RHIDescriptorIndex{ 9 } );
    mirror.recordRewrite( RHIDescriptorIndex{ 9 } );
    mirror.recordRewrite( RHIDescriptorIndex{ 4 } );
    for ( uint32 slot = 0; slot < constant::render::kMaxFrameCountInFlight; ++slot )
    {
        vector<RHIDescriptorIndex> listWritten;
        mirror.flushSlot( slot, [&listWritten]( RHIDescriptorIndex index )
        { listWritten.push_back( index ); } );
        SW_EXPECT_EQUAL( static_cast<size_t>( 2 ), listWritten.size() );
        // 다시 들어와도 쓸 것이 없다.
        uint32 secondCount{ 0 };
        mirror.flushSlot( slot, [&secondCount]( RHIDescriptorIndex )
        { ++secondCount; } );
        SW_EXPECT_EQUAL( 0u, secondCount );
    }
}

/**
 * @brief [RHIDescriptorRingMirrorTest] 그 사이 놓인 번호는 쓰는 쪽이 등록표를 보고 건너뛴다 — 미러는 예약만 하고 값은 등록표가 든다
 */
SW_TEST_CASE( RHIDescriptorRingMirrorTest, ReleasedIndexIsSkipped )
{
    RHIBindlessRegistry<RHITextureHandle, RHIBindlessTextureOwnerOf> registry;
    RHIDescriptorRingMirror                                          mirror;
    const RHIDescriptorIndex                                         index = registry.allocate( RHITextureHandle{ 5 } );
    SW_REQUIRE_TRUE( registry.rebind( index, RHITextureHandle{ 6 } ) );
    mirror.recordRewrite( index );
    SW_REQUIRE_TRUE( registry.release( index, RHIBindlessReuse::AfterFence ) );
    uint32 writtenCount{ 0 };
    mirror.flushSlot( 0, [&registry, &writtenCount]( RHIDescriptorIndex pending )
    {
        if ( registry.isLive( pending ) )
            ++writtenCount;
    } );
    SW_EXPECT_EQUAL( 0u, writtenCount );
}

/**
 * @brief [RHIBindlessRegistryTest] 번호 3 만 개가 산 표에서 자원 1 만 개를 부숴도 칸 전체를 훑지 않는다(감사 R-5 — 레벨 언로드 히치)
 * @details 상한은 넉넉하게 둔다 — 예전 술어 순회는 1 만 × 3 만 = 3 억 비교라 Debug 에서 수 초였고, 주인 목록은 놓는 번호 수만큼만 돈다.
 */
SW_TEST_CASE( RHIBindlessRegistryTest, DestroyDoesNotScanWholeTable )
{
    constexpr uint32 kOwnerCount         = 10000;
    constexpr uint32 kIndexPerOwner      = 3;
    constexpr int64  kBudgetMilliseconds = constant::time::kMillisecondsPerSecond; // 1 초

    RHIBindlessRegistry<RHITextureHandle, RHIBindlessTextureOwnerOf> registry;
    for ( uint32 index = 0; index < kOwnerCount * kIndexPerOwner; ++index )
    {
        SW_EXPECT_NOT_EQUAL( kInvalidDescriptorIndex, registry.allocate( static_cast<RHITextureHandle>( index % kOwnerCount + 1 ) ) );
    }

    uint32          releasedCount{ 0 };
    const Stopwatch stopwatch;
    for ( uint32 owner = 1; owner <= kOwnerCount; ++owner )
    {
        registry.unregisterTexture( RHIBindlessReuse::Immediately, RHITextureHandle{ owner }, [&releasedCount]( RHIDescriptorIndex )
        { ++releasedCount; } );
    }
    const int64 elapsed = stopwatch.getElapsed().toMilliseconds();
    SW_EXPECT_EQUAL( kOwnerCount * kIndexPerOwner, releasedCount );
    SW_EXPECT_TRUE( elapsed < kBudgetMilliseconds );
}

/**
 * @brief [RHIFrameFenceRingTest] 칸이 한 바퀴 돌면 가장 오래된 프레임을 기다리고, 끝난 프레임만 오래된 순서로 거둔다
 */
SW_TEST_CASE( RHIFrameFenceRingTest, BoundsFramesInFlightAndRetiresInOrder )
{
    constexpr uint32  kSlots = RHIFrameFenceRing::kSlotCount;
    RHIFrameFenceRing ring;
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), ring.getRecordingSerial() );
    SW_EXPECT_TRUE( ring.isIdle() );

    uint32 waitCount{ 0 };
    for ( uint32 frame = 0; frame < kSlots; ++frame )
    {
        SW_EXPECT_TRUE( ring.waitForRecordingSlot( [&waitCount]( uint32, uint64 )
        { ++waitCount; return true; } ) );
        SW_EXPECT_EQUAL( frame, ring.getRecordingSlot() );
        SW_EXPECT_EQUAL( static_cast<uint64>( frame + 1 ), ring.markSubmitted() );
    }
    SW_EXPECT_EQUAL( 0u, waitCount ); // 칸이 모두 처음 쓰인다
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), ring.getRecordingSlotBusySerial() );

    // 2 번이 끝났다고 해도 1 번이 안 끝났으면 워터마크는 그대로다(순서대로만 거둔다).
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), ring.retire( []( uint32, uint64 serial )
    { return serial != 1; } ) );

    uint64 waitedSerial{ 0 };
    SW_EXPECT_TRUE( ring.waitForRecordingSlot( [&waitedSerial]( uint32 slot, uint64 serial )
    {
        waitedSerial = serial;
        return slot == RHIFrameFenceRing::getSlot( serial );
    } ) );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), waitedSerial );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), ring.getCompletedSerial() );
    SW_EXPECT_EQUAL( static_cast<uint64>( 0 ), ring.getRecordingSlotBusySerial() );

    ring.markAllCompleted();
    SW_EXPECT_TRUE( ring.isIdle() );
    ring.markCompleted( 1 ); // 뒤로 가지 않는다
    SW_EXPECT_EQUAL( static_cast<uint64>( kSlots ), ring.getCompletedSerial() );
}

/**
 * @brief [RHIResourceSlotTableTest] 놓은 칸은 놓을 때 기록 중이던 프레임의 완료 시리얼 전에는 다시 주지 않고, 완료 뒤에는 준다(가짜 펜스)
 * @details 변이: 놓은 칸을 곧바로 되돌리면(LIFO) 둘째 값이 쥔 포인터 자리에 들어가 첫 단언이 진다. 낸 시리얼(완료 전)로 판정하면 셋째가, 세워 둔 칸을 되돌리지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( RHIResourceSlotTableTest, ReleasedSlotWaitsForTheCompletedSerial )
{
    RHIFrameFenceRing                                                                    ring;
    SlotHandleTable<uint32, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle> table{ ring };
    const RHIBufferHandle                                                                first  = table.insert( 42u );
    const uint32* const                                                                  pFirst = table.find( first );
    SW_REQUIRE_NOT_NULL( pFirst );
    uint32 taken{ 0 };
    SW_REQUIRE_TRUE( table.take( first, taken ) ); // 기록 중 시리얼 1 에서 놓는다

    const RHIBufferHandle second = table.insert( 99u );
    SW_EXPECT_EQUAL( 42u, *pFirst ); // 쥔 포인터가 새 값을 옛 핸들의 값으로 읽지 않는다
    SW_EXPECT_TRUE( table.find( second ) != pFirst );
    SW_EXPECT_EQUAL( static_cast<uint64>( 1 ), ring.markSubmitted() ); // 냈지만 GPU 가 아직 읽을 수 있다
    SW_EXPECT_TRUE( table.find( table.insert( 7u ) ) != pFirst );
    ring.markCompleted( 1 );
    SW_EXPECT_TRUE( table.find( table.insert( 8u ) ) == pFirst );
}

/**
 * @brief [RHIResourceSlotTableTest] 프레임을 열지 않아도 GPU 를 기다린 뒤에는 놓은 칸이 돌아온다 — 굽기 · 쿠킹 도구에서 표가 끝없이 자라지 않는다
 * @details 변이: `IRHIDevice::waitIdle` 이 `RHIFrameFenceRing::markIdleWait` 를 부르지 않으면 새 값이 다른 칸에 들어가 진다.
 */
SW_TEST_CASE( RHIResourceSlotTableTest, WaitIdleReturnsReleasedSlots )
{
    test::FakeRHIDevice                                                                  device;
    SlotHandleTable<uint32, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle> table{ device._frameFenceRing };
    const RHIBufferHandle                                                                first  = table.insert( 42u );
    const uint32* const                                                                  pFirst = table.find( first );
    uint32                                                                               taken{ 0 };
    SW_REQUIRE_TRUE( table.take( first, taken ) );
    device.waitIdle( RHIWaitIdleReason::Resize );
    SW_EXPECT_TRUE( table.find( table.insert( 7u ) ) == pFirst );
}

/**
 * @brief [RHIResourceSlotTableTest] 열린 프레임 안의 GPU 대기는 놓은 칸을 풀지 않는다 — 그 프레임이 기록하고 아직 내지 않은 일이 옛 칸을 본다. 프레임이 끝나면(가짜 펜스) 돌아온다
 * @details 변이: `waitIdle` 이 열린 프레임에서도 `markIdleWait` 를 부르면 첫 단언이, 완료를 보지 않으면 둘째 단언이 진다.
 */
SW_TEST_CASE( RHIResourceSlotTableTest, WaitIdleInsideAFrameKeepsReleasedSlots )
{
    test::FakeRHIDevice                                                                  device;
    SlotHandleTable<uint32, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle> table{ device._frameFenceRing };
    device.beginFrame();
    const RHIBufferHandle first  = table.insert( 42u );
    const uint32* const   pFirst = table.find( first );
    uint32                taken{ 0 };
    SW_REQUIRE_TRUE( table.take( first, taken ) );
    device.waitIdle( RHIWaitIdleReason::Resize );
    SW_EXPECT_TRUE( table.find( table.insert( 7u ) ) != pFirst );
    device.endFrame();
    device.completeGPUFrames();
    SW_EXPECT_TRUE( table.find( table.insert( 8u ) ) == pFirst );
}

/**
 * @brief [RHIResourceSlotTableTest] 세대가 올라가면 옛 핸들은 무효다
 */
SW_TEST_CASE( RHIResourceSlotTableTest, GenerationInvalidatesStaleHandles )
{
    const RHIFrameFenceRing                                                              ring;
    SlotHandleTable<uint32, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle> table{ ring };
    const RHIBufferHandle                                                                first = table.insert( 42u );
    SW_EXPECT_TRUE( first != nullptr );
    uint32* pSlot = table.find( first );
    SW_REQUIRE_NOT_NULL( pSlot );
    SW_EXPECT_EQUAL( 42u, *pSlot );

    uint32 taken{ 0 };
    SW_EXPECT_TRUE( table.take( first, taken ) );
    SW_EXPECT_EQUAL( 42u, taken );
    SW_EXPECT_TRUE( table.find( first ) == nullptr );

    const RHIBufferHandle second = table.insert( 99u );
    SW_EXPECT_TRUE( second != nullptr );
    SW_EXPECT_TRUE( second != first );
    SW_EXPECT_TRUE( table.find( first ) == nullptr );
    uint32* pReused = table.find( second );
    SW_REQUIRE_NOT_NULL( pReused );
    SW_EXPECT_EQUAL( 99u, *pReused );
}

/**
 * @brief [RHIResourceSlotTableTest] 칸 번호가 같아도 세대가 다른 종류별 핸들은 찾기 · 놓기 모두 거절하고, 같은 핸들을 두 번 놓으면 두 번째는 false 다
 * @details 변이: `get` 이 세대를 보지 않으면 첫 단언이, `erase` 가 세대를 보지 않거나 늘 true 를 돌려주면 둘째 · 넷째 단언이 진다.
 */
SW_TEST_CASE( RHIResourceSlotTableTest, RejectsHandleOfAnotherGeneration )
{
    const RHIFrameFenceRing                                                              ring;
    SlotHandleTable<uint32, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle> table{ ring };
    const RHIBufferHandle                                                                live            = table.insert( 42u );
    const SlotHandle                                                                     slot            = live.getSlot();
    const RHIBufferHandle                                                                otherGeneration = RHIBufferHandle::fromSlot( SlotHandle::make( slot.index(), slot.generation() + 1u ) );

    SW_EXPECT_TRUE( table.find( otherGeneration ) == nullptr );
    SW_EXPECT_FALSE( table.erase( otherGeneration ) );
    SW_REQUIRE_NOT_NULL( table.find( live ) ); // 거절한 핸들이 산 칸을 비우지 않았다
    SW_EXPECT_TRUE( table.erase( live ) );
    SW_EXPECT_FALSE( table.erase( live ) );
    SW_EXPECT_TRUE( table.find( live ) == nullptr );
}

/**
 * @brief [RHIShaderRequestTest] 파이프라인 서술체를 컴파일 요청으로 해석하는 규칙 — 네 백엔드가 같이 쓴다
 * @details 진입점 기본값, define 은 두 스테이지에, 픽셀 스테이지는 PS 경로가 있을 때만(뎁스 전용도 — 알파 컷오프),
 *          RT 수는 뎁스 전용 0 / 그 밖 1 이상. 백엔드마다 규칙을 복사하면 어느 하나가 define 이나 뎁스 전용 판정을
 *          빠뜨린다 — 규칙이 한 곳이면 빠질 자리가 없다. 경로는 읽지 않으므로 아무 글이나 된다.
 */
SW_TEST_CASE( RHIShaderRequestTest, ResolvesEntryPointsDefinesAndDepthOnly )
{
    RHIPipelineStateDesc desc{};
    desc._vertexShaderPath = "test/shaders/request.hlsl";
    desc._pixelShaderPath  = "test/shaders/request.hlsl";
    desc._listShaderDefine = { "SW_FORWARD=1", "FOO" };

    // 1) 기본: 진입점 기본값, define 은 두 스테이지에, RT 1.
    const RHIGraphicsShaderRequest plain = RHIShaderRequestTestAccess::resolveGraphics( desc, RHIBackend::DirectX12, RHICapabilities{} );
    SW_EXPECT_TRUE( plain._bHasPixelShader != SW_FALSE );
    SW_EXPECT_TRUE( plain._bDepthOnly == SW_FALSE );
    SW_EXPECT_EQUAL( 1u, plain._renderTargetCount );
    SW_EXPECT_EQUAL( string( "VSMain" ), plain._vertex._entryPoint );
    SW_EXPECT_EQUAL( string( "PSMain" ), plain._pixel._entryPoint );
    SW_EXPECT_TRUE( plain._vertex._stage == ShaderStage::Vertex && plain._pixel._stage == ShaderStage::Pixel );
    SW_EXPECT_TRUE( plain._vertex._targetFormat == RHIBackend::DirectX12 );
    SW_EXPECT_EQUAL( size_t( 2 ), plain._vertex._listDefine.size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), plain._pixel._listDefine.size() );
    SW_EXPECT_EQUAL( string( "FOO" ), plain._pixel._listDefine[1]._name );
    SW_EXPECT_EQUAL( string( "1" ), plain._pixel._listDefine[1]._value ); // 값 없는 define 은 1

    // 2) 명시한 진입점은 그대로.
    desc._vertexEntryPoint               = "MyVS";
    desc._pixelEntryPoint                = "MyPS";
    const RHIGraphicsShaderRequest named = RHIShaderRequestTestAccess::resolveGraphics( desc, RHIBackend::Vulkan, RHICapabilities{} );
    SW_EXPECT_EQUAL( string( "MyVS" ), named._vertex._entryPoint );
    SW_EXPECT_EQUAL( string( "MyPS" ), named._pixel._entryPoint );

    // 3) 뎁스 전용(RT 0 + 뎁스 테스트): RT 0. PS 경로가 있으면 PS 를 둔다(알파 컷오프의 버리기) — 패스 PSO 는 FrameRenderer 가 경로를 비운다.
    desc._renderTargetCount                  = 0;
    desc._renderState._bEnableDepthTest      = SW_TRUE;
    const RHIGraphicsShaderRequest depthOnly = RHIShaderRequestTestAccess::resolveGraphics( desc, RHIBackend::DirectX11, RHICapabilities{} );
    SW_EXPECT_TRUE( depthOnly._bDepthOnly != SW_FALSE );
    SW_EXPECT_TRUE( depthOnly._bHasPixelShader != SW_FALSE );
    SW_EXPECT_EQUAL( 0u, depthOnly._renderTargetCount );

    // 4) RT 0 인데 뎁스 테스트가 없으면 뎁스 전용이 아니다 — RT 는 1 로 올리고 PS 는 붙는다.
    desc._renderState._bEnableDepthTest    = SW_FALSE;
    const RHIGraphicsShaderRequest noDepth = RHIShaderRequestTestAccess::resolveGraphics( desc, RHIBackend::OpenGL, RHICapabilities{} );
    SW_EXPECT_TRUE( noDepth._bDepthOnly == SW_FALSE );
    SW_EXPECT_TRUE( noDepth._bHasPixelShader != SW_FALSE );
    SW_EXPECT_EQUAL( 1u, noDepth._renderTargetCount );

    // 5) PS 경로가 비면 PS 없음 (RT 는 그대로).
    desc._renderTargetCount = 2;
    desc._pixelShaderPath.clear();
    const RHIGraphicsShaderRequest noPs = RHIShaderRequestTestAccess::resolveGraphics( desc, RHIBackend::DirectX12, RHICapabilities{} );
    SW_EXPECT_TRUE( noPs._bHasPixelShader == SW_FALSE );
    SW_EXPECT_EQUAL( 2u, noPs._renderTargetCount );
}

/**
 * @brief [RHIConstantBufferMirrorTest] 한 번 쓴 값이 링이 도는 동안 나머지 칸에 채워지고, 다 채우면 목록에서 빠진다
 * @details 링 상수버퍼의 칸 `kMaxFrameCountInFlight` 개를 배열로 흉내 낸다. 칸 0 에 쓰고 링을 한 바퀴 돌리면 모든 칸이 같은 값이어야
 *          한다. 채우는 도중 짧은 쓰기는 앞부분만 덮고, 부순 버퍼는 채우지 않는다.
 */
SW_TEST_CASE( RHIConstantBufferMirrorTest, FillsStaleSlotsOnceAndForgets )
{
    constexpr uint32 kSlotCount = constant::render::kMaxFrameCountInFlight;
    constexpr uint32 kSlotBytes = 8;
    uint8            arrSlot[kSlotCount][kSlotBytes]{};
    uint32           writeCount{ 0 };
    auto             writeSlot = [&arrSlot, &writeCount]( RHIBufferHandle buffer, uint32 slot, uint32 offset, const void* pData, uint32 size )
    {
        SW_EXPECT_EQUAL( RHIBufferHandle{ 7 }, buffer );
        SW_EXPECT_EQUAL( 0u, offset );
        Memory::copy( arrSlot[slot], pData, size );
        ++writeCount;
    };

    RHIConstantBufferMirror shadow;
    const uint8             arrFirst[kSlotBytes] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    shadow.write( RHIBufferHandle{ 7 }, 0, 0, arrFirst, kSlotBytes, writeSlot );
    SW_EXPECT_EQUAL( 1u, writeCount );

    // 같은 칸으로 돌아와도(아직 다른 칸이 남았다) 다시 쓰지 않는다.
    shadow.fillSlot( 0, writeSlot );
    SW_EXPECT_EQUAL( 1u, writeCount );

    for ( uint32 slot = 1; slot < kSlotCount; ++slot )
    {
        shadow.fillSlot( slot, writeSlot );
    }
    SW_EXPECT_EQUAL( kSlotCount, writeCount );
    for ( uint32 slot = 0; slot < kSlotCount; ++slot )
    {
        SW_EXPECT_TRUE( Memory::compare( arrSlot[slot], arrFirst, kSlotBytes ) == 0 );
    }

    // 다 채운 뒤에는 링이 더 돌아도 아무것도 쓰지 않는다.
    shadow.fillSlot( 1, writeSlot );
    SW_EXPECT_EQUAL( kSlotCount, writeCount );

    // 짧은 쓰기: 앞 두 바이트만 바뀌고 뒤는 그대로여야 한다.
    const uint8 arrPrefix[2] = { 9, 9 };
    shadow.write( RHIBufferHandle{ 7 }, 0, 1, arrPrefix, 2, writeSlot );
    shadow.fillSlot( 2 % kSlotCount, writeSlot );
    const uint8 arrExpected[kSlotBytes] = { 9, 9, 3, 4, 5, 6, 7, 8 };
    SW_EXPECT_TRUE( Memory::compare( arrSlot[2 % kSlotCount], arrExpected, kSlotBytes ) == 0 );

    // 부순 버퍼는 채우지 않는다.
    shadow.remove( RHIBufferHandle{ 7 } );
    const uint32 writeCountBeforeRemove = writeCount;
    for ( uint32 slot = 0; slot < kSlotCount; ++slot )
    {
        shadow.fillSlot( slot, writeSlot );
    }
    SW_EXPECT_EQUAL( writeCountBeforeRemove, writeCount );
}

/**
 * @brief [RHIConstantBufferMirrorTest] 칸이 다른 버퍼들도 채우기 한 번에 모두 채우고, 부수는 쪽의 레코드 거두기는 그 버퍼만 잊은 뒤 같은 잠금 안에서 돈다
 * @details 변이: 채우기가 첫 칸만 돌면 쓴 수가, 지우기가 다른 버퍼까지 잊으면 남은 수가 진다.
 */
SW_TEST_CASE( RHIConstantBufferMirrorTest, EveryShardFillsAndRemoveRunsTheRelease )
{
    constexpr uint32        kBufferCount = 40;
    RHIConstantBufferMirror mirror;
    uint32                  writeCount{ 0 };
    const auto              writeSlot = [&writeCount]( RHIBufferHandle, uint32, uint32, const void*, uint32 )
    { ++writeCount; };
    const uint32 value{ 5 };
    for ( uint32 index = 1; index <= kBufferCount; ++index )
    {
        mirror.write( RHIBufferHandle{ index }, 0, 0, &value, sizeof( value ), writeSlot );
    }
    writeCount = 0;
    mirror.fillSlot( 1, writeSlot );
    SW_EXPECT_EQUAL( kBufferCount, writeCount );
    uint32 releaseCount{ 0 };
    mirror.remove( RHIBufferHandle{ 17 }, [&releaseCount]()
    { ++releaseCount; } );
    SW_EXPECT_EQUAL( 1u, releaseCount );
    writeCount = 0;
    mirror.fillSlot( 2 % constant::render::kMaxFrameCountInFlight, writeSlot );
    SW_EXPECT_EQUAL( kBufferCount - 1u, writeCount );

    mirror.write( RHIBufferHandle{ 1 }, 0, 0, &value, sizeof( value ), writeSlot );
    mirror.clear();
    writeCount = 0;
    mirror.fillSlot( 1, writeSlot );
    SW_EXPECT_EQUAL( 0u, writeCount );
}

/**
 * @brief [RHIConstantBufferMirrorTest] 페이지의 두 구간(같은 버퍼, 다른 오프셋)은 따로 기억 · 채우고, 페이지를 부수면 둘 다 잊는다(감사 R-4)
 */
SW_TEST_CASE( RHIConstantBufferMirrorTest, KeepsPageSlicesApart )
{
    constexpr uint32 kSlotCount = constant::render::kMaxFrameCountInFlight;
    constexpr uint32 kPageBytes = 512;
    uint8            arrSlot[kSlotCount][kPageBytes]{};
    uint32           writeCount{ 0 };
    auto             writeSlot = [&arrSlot, &writeCount]( RHIBufferHandle, uint32 slot, uint32 offset, const void* pData, uint32 size )
    {
        Memory::copy( arrSlot[slot] + offset, pData, size );
        ++writeCount;
    };

    RHIConstantBufferMirror shadow;
    const uint8             arrFirst[4] = { 1, 2, 3, 4 };
    const uint8             arrSecond[4]    = { 5, 6, 7, 8 };
    shadow.write( RHIBufferHandle{ 9 }, 0, 0, arrFirst, 4, writeSlot );
    shadow.write( RHIBufferHandle{ 9 }, 256, 0, arrSecond, 4, writeSlot );

    shadow.fillSlot( 1 % kSlotCount, writeSlot );
    SW_EXPECT_TRUE( Memory::compare( arrSlot[1 % kSlotCount], arrFirst, 4 ) == 0 );
    SW_EXPECT_TRUE( Memory::compare( arrSlot[1 % kSlotCount] + 256, arrSecond, 4 ) == 0 );

    shadow.remove( RHIBufferHandle{ 9 } );
    writeCount = 0;
    shadow.fillSlot( 2 % kSlotCount, writeSlot );
    SW_EXPECT_EQUAL( 0u, writeCount );
}

/**
 * @brief [RHIConstantBufferMirrorTest] 칸 쓰기는 칸 · 버퍼 끝에 딱 맞으면 받고, 1 바이트라도 넘거나 칸 번호가 링 밖이면 자르지 않고 거절한다
 * @details 변이: 칸 크기로 잘라 쓰면(옛 Vulkan) 둘째 단언이, 칸 번호를 보지 않으면 셋째 단언이, 버퍼 크기를 보지 않으면 넷째 단언이 진다.
 */
SW_TEST_CASE( RHIConstantBufferMirrorTest, SlotWriteMustFitSlotAndBuffer )
{
    constexpr uint32 kSlotCount  = constant::render::kMaxFrameCountInFlight;
    constexpr uint64 kSlotBytes  = 256;
    constexpr uint64 kTotalBytes = kSlotBytes * kSlotCount;
    uint64           writeOffset{ 0 };
    SW_REQUIRE_TRUE( RHIConstantBufferMirror::tryGetSlotWriteOffset( kSlotBytes, kSlotCount - 1u, 192, 64, kTotalBytes, writeOffset ) );
    SW_EXPECT_EQUAL( kSlotBytes * ( kSlotCount - 1u ) + 192u, writeOffset );
    SW_EXPECT_FALSE( RHIConstantBufferMirror::tryGetSlotWriteOffset( kSlotBytes, 0, 196, 64, kTotalBytes, writeOffset ) );
    SW_EXPECT_FALSE( RHIConstantBufferMirror::tryGetSlotWriteOffset( kSlotBytes, kSlotCount, 0, 4, kTotalBytes * 2u, writeOffset ) );
    SW_EXPECT_FALSE( RHIConstantBufferMirror::tryGetSlotWriteOffset( kSlotBytes, kSlotCount - 1u, 0, 4, kSlotBytes, writeOffset ) );
    SW_EXPECT_FALSE( RHIConstantBufferMirror::tryGetSlotWriteOffset( kSlotBytes, 0, 0, 0, kTotalBytes, writeOffset ) );
}

/**
 * @brief [RHITrackedStateTest] 같은 상태로의 전이는 한 번만 이기고, 이긴 쪽이 옛 상태를 받는다
 */
SW_TEST_CASE( RHITrackedStateTest, TransitionReportsBeforeOnce )
{
    RHITrackedState<uint32> state;
    uint32                  before{ 99 };
    SW_EXPECT_EQUAL( 0u, state.load() );
    SW_EXPECT_TRUE( state.transitionTo( 5u, before ) );
    SW_EXPECT_EQUAL( 0u, before );
    SW_EXPECT_FALSE( state.transitionTo( 5u, before ) );
    state.store( 2u );
    SW_EXPECT_TRUE( state.transitionTo( 5u, before ) );
    SW_EXPECT_EQUAL( 2u, before );
}

/**
 * @brief [RHITrackedSubresourceStateTest] 밉 하나만 옮기면 그 서브리소스만 배리어를 내고, 나머지는 옛 상태로 남는다
 * @details 예전 추적은 자원 하나에 값 하나라 밉 하나를 렌더 타깃으로 쓰려면 전체를 옮겨야 했다(다른 밉을 읽는 다운샘플이 같은 자원에서 불가능).
 */
SW_TEST_CASE( RHITrackedSubresourceStateTest, PartialTransitionSplitsAndCollapses )
{
    RHITrackedSubresourceState<uint32> state;
    state.initialize( 4u, 2u, 1u );
    vector<uint32> listEmitted;
    vector<uint32> listBefore;
    const auto     record = [&listEmitted, &listBefore]( uint32 subresource, uint32 before )
    {
        listEmitted.push_back( subresource );
        listBefore.push_back( before );
    };

    // 면 1 의 밉 2 하나 — 서브리소스 2 + 1 * 4 = 6.
    SW_EXPECT_EQUAL( 1u, state.transitionTo( RHISubresourceRangeTestAccess::makeSingle( 2u, 1u ), 9u, record ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEmitted.size() );
    SW_EXPECT_EQUAL( 6u, listEmitted[0] );
    SW_EXPECT_EQUAL( 1u, listBefore[0] );
    uint32 whole{ 0 };
    SW_EXPECT_FALSE( state.tryLoadWhole( whole ) );
    // 갈라진 상태는 서브리소스 번호 순서로 전부 훑힌다(`forEachState`).
    vector<uint32> listState;
    state.forEachState( [&listState]( uint32, uint32 current )
    {
        listState.push_back( current );
    } );
    SW_REQUIRE_EQUAL( size_t{ 8 }, listState.size() );
    SW_EXPECT_EQUAL( 9u, listState[6] );
    SW_EXPECT_EQUAL( 1u, listState[2] );

    // 같은 서브리소스를 같은 상태로 — 낼 것이 없다.
    SW_EXPECT_EQUAL( 0u, state.transitionTo( RHISubresourceRangeTestAccess::makeSingle( 2u, 1u ), 9u, record ) );

    // 전체를 옮기면 남은 일곱 칸만 배리어를 내고 값 하나로 접힌다.
    listEmitted.clear();
    SW_EXPECT_EQUAL( 7u, state.transitionTo( RHISubresourceRange{}, 9u, record ) );
    SW_EXPECT_TRUE( state.tryLoadWhole( whole ) );
    SW_EXPECT_EQUAL( 9u, whole );

    // 접힌 뒤 전체 전이는 배리어 하나(모든 서브리소스)다.
    listEmitted.clear();
    SW_EXPECT_EQUAL( 1u, state.transitionTo( RHISubresourceRange{}, 3u, record ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEmitted.size() );
    SW_EXPECT_EQUAL( RHITrackedSubresourceState<uint32>::kWholeResource, listEmitted[0] );
}

/**
 * @brief [RHITrackedStateTest] 여러 워커가 같은 자원을 같은 상태로 옮기면 배리어를 낼 쪽은 하나다(병렬 레벨 기록 — 락 없는 비교 교환)
 */
SW_TEST_CASE( RHITrackedStateTest, ConcurrentTransitionHasOneWinner )
{
    constexpr uint32        kWorkerCount = 8;
    RHITrackedState<uint32> state;
    atomic<uint32>          winnerCount{ 0 };
    vector<thread>     listWorker;
    for ( uint32 worker = 0; worker < kWorkerCount; ++worker )
    {
        listWorker.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&state, &winnerCount]()
        {
            uint32 before{ 0 };
            if ( state.transitionTo( 7u, before ) )
                winnerCount.fetch_add( 1u );
        } );
    }
    for ( thread& worker : listWorker )
    {
        worker.join();
    }
    SW_EXPECT_EQUAL( 1u, winnerCount.load() );
    SW_EXPECT_EQUAL( 7u, state.load() );
}

/**
 * @brief [RHIListTrackedStateTest] 두 리스트를 어느 차례로 기록해도, 제출 순서대로 publish 하면 직렬로 기록했을 때와 같은 배리어가 같은 순서로 나온다
 * @details 자원 하나를 앞 리스트가 1 → 5 로, 뒤 리스트가 5 → 2 → 5 로 쓴다. 뒤 리스트를 먼저 기록해 레코드가 아직 1 일 때 첫 전이를 만든다.
 */
SW_TEST_CASE( RHIListTrackedStateTest, PublishInSubmitOrderMatchesSerial )
{
    struct Barrier
    {
        uint32 _before;
        uint32 _after;
        bool   operator==( const Barrier& other ) const { return _before == other._before && _after == other._after; }
    };
    const auto transition = []( RHITrackedState<uint32>& state, uint32 desired, vector<Barrier>& outListBarrier )
    {
        uint32 before{ 0 };
        if ( state.transitionTo( desired, before ) )
            outListBarrier.push_back( Barrier{ before, desired } );
    };

    RHITrackedState<uint32> serialRecord;
    serialRecord.store( 1u );
    vector<Barrier> listSerial;
    transition( serialRecord, 5u, listSerial );
    transition( serialRecord, 5u, listSerial );
    transition( serialRecord, 2u, listSerial );
    transition( serialRecord, 5u, listSerial );

    RHITrackedState<uint32> record;
    record.store( 1u );
    vector<Barrier>                              listLaterBarrier;
    RHIListTrackedState<RHITrackedState<uint32>> laterList{ record };
    laterList.require( 5u );
    transition( laterList._exit, 5u, listLaterBarrier ); // 첫 전이는 받는 상태로 적혀 배리어가 없다
    transition( laterList._exit, 2u, listLaterBarrier );
    transition( laterList._exit, 5u, listLaterBarrier );
    RHIListTrackedState<RHITrackedState<uint32>> earlierList{ record };
    earlierList.require( 5u );
    SW_EXPECT_EQUAL( 1u, record.load() );

    vector<Barrier> listSubmitted;
    const auto      addEntryBarrier = [&listSubmitted]( uint32 current, uint32 entry )
    {
        if ( current != entry )
            listSubmitted.push_back( Barrier{ current, entry } );
    };
    record.publish( earlierList._entry, earlierList._exit, addEntryBarrier );
    record.publish( laterList._entry, laterList._exit, addEntryBarrier );
    for ( const Barrier& barrier : listLaterBarrier )
    {
        listSubmitted.push_back( barrier );
    }

    SW_EXPECT_EQUAL( serialRecord.load(), record.load() );
    SW_REQUIRE_EQUAL( listSerial.size(), listSubmitted.size() );
    for ( size_t index = 0; index < listSerial.size(); ++index )
    {
        SW_EXPECT_TRUE( listSerial[index] == listSubmitted[index] );
    }
}

/**
 * @brief [RHIListTrackedStateTest] 밉 하나를 처음 옮긴 리스트는 그 밉을 옮긴 상태로 받고 나머지는 레코드의 상태로 받는다. 처음 상태(0)로는 받지 않는다
 */
SW_TEST_CASE( RHIListTrackedStateTest, PartialRequirePublishesPerSubresource )
{
    RHITrackedSubresourceState<uint32> record;
    record.initialize( 2u, 1u, 3u );
    RHIListTrackedState<RHITrackedSubresourceState<uint32>> list{ record };
    list.require( RHISubresourceRangeTestAccess::makeSingle( 1u, 0u ), 5u );

    // 앞에 제출된 리스트가 그 사이 전체를 4 로 옮겼다.
    record.storeWhole( 4u );
    vector<uint32> listEntry;
    record.publish( list._entry, list._exit, [&listEntry]( uint32 subresource, uint32 current, uint32 entry )
    {
        SW_EXPECT_EQUAL( static_cast<uint32>( listEntry.size() ), subresource );
        SW_EXPECT_EQUAL( 4u, current );
        listEntry.push_back( entry );
    } );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listEntry.size() );
    SW_EXPECT_EQUAL( 3u, listEntry[0] );
    SW_EXPECT_EQUAL( 5u, listEntry[1] );
    uint32 whole{ 0 };
    SW_EXPECT_FALSE( record.tryLoadWhole( whole ) );

    // 아직 내용이 없는 자원(처음 상태)이면 나머지 밉도 옮긴 상태로 받는다 — 앞 리스트가 쓴 내용을 버리지 않는다.
    RHITrackedSubresourceState<uint32> fresh;
    fresh.initialize( 2u, 1u, 0u );
    RHIListTrackedState<RHITrackedSubresourceState<uint32>> freshList{ fresh };
    freshList.require( RHISubresourceRangeTestAccess::makeSingle( 1u, 0u ), 5u );
    SW_REQUIRE_TRUE( freshList._entry.tryLoadWhole( whole ) );
    SW_EXPECT_EQUAL( 5u, whole );
}

SW_TEST_FILE_END()
