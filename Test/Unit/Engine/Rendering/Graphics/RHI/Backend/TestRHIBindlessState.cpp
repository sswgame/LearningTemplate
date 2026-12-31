#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessState.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestRHIBindlessState )

// 번호 표의 변경 값(`findChangeSerial`)은 번호가 가리키는 것이 바뀌었을 수 있으면 달라진다. WebGPU 컨텍스트가 이 값이 같으면 바인드 그룹 항목을 다시 풀지 않는다.
// 생존 조회(`isLive`)는 잠금 없이 읽는다 — 개발 검사가 병렬 기록 중 드로우마다 묻는다.

using namespace sw;

/**
 * @brief [RHIBindlessStateTest] 생존 조회는 등록 · 해제 · 비우기를 따르고 잠금을 잡지 않는다
 * @details 변이: `isLive` 가 `_mutex` 를 잡으면 배타 잠금을 쥔 채 묻는 구간이 멈춘다. 번호는 칸 청크 하나(1024)를 넘겨 둘째 청크까지 쓴다.
 */
SW_TEST_CASE( RHIBindlessStateTest, LivenessFollowsRegistrationWithoutTheLock )
{
    RHIBindlessState<RHIBindlessResourceEntry, RHIBindlessResourceEntry, RHIBindlessResourceEntry> state;

    constexpr uint32         kBufferCount = 1500;
    const RHIDescriptorIndex texture      = state.registerTexture( RHIBindlessResourceEntry{ RHIBufferHandle{ 0 }, RHITextureHandle{ 1 } } );
    for ( uint32 i = 0; i < kBufferCount; ++i )
    {
        SW_REQUIRE_TRUE( state.registerBuffer( RHIBindlessResourceEntry{ RHIBufferHandle{ i + 1 }, RHITextureHandle{ 0 } } ) == RHIDescriptorIndex{ i } );
    }
    const RHIDescriptorIndex released{ 1200u };
    SW_REQUIRE_TRUE( state.unregisterBuffer( released ) );

    {
        unique_lock<RHIBindlessMutex> lock{ state._mutex };
        SW_EXPECT_TRUE( state.isLive( RHIViewableType::Texture, texture ) );
        SW_EXPECT_TRUE( state.isLive( RHIViewableType::Buffer, RHIDescriptorIndex{ 0u } ) );
        SW_EXPECT_TRUE( state.isLive( RHIViewableType::Buffer, RHIDescriptorIndex{ kBufferCount - 1 } ) );
        SW_EXPECT_FALSE( state.isLive( RHIViewableType::Buffer, released ) );
        SW_EXPECT_FALSE( state.isLive( RHIViewableType::Buffer, RHIDescriptorIndex{ kBufferCount } ) );
        SW_EXPECT_FALSE( state.isLive( RHIViewableType::Texture, RHIDescriptorIndex{ 1u } ) );
        SW_EXPECT_FALSE( state.isLive( RHIViewableType::Buffer, RHIDescriptorIndex{} ) );
    }

    state._buffer.clear();
    SW_EXPECT_FALSE( state.isLive( RHIViewableType::Buffer, RHIDescriptorIndex{ 0u } ) );
}

/**
 * @brief [RHIBindlessStateTest] 다른 스레드가 표를 키우는 동안에도 산 번호는 늘 살아 있다고 답한다
 * @details 칸이 옮겨지는 배열이면 등록이 표를 늘리는 순간 잠금 없는 읽기가 풀린 메모리를 본다.
 */
SW_TEST_CASE( RHIBindlessStateTest, LivenessHoldsWhileAnotherThreadGrowsTheTable )
{
    RHIBindlessState<RHIBindlessResourceEntry, RHIBindlessResourceEntry, RHIBindlessResourceEntry> state;

    const RHIDescriptorIndex anchor = state.registerBuffer( RHIBindlessResourceEntry{ RHIBufferHandle{ 1 }, RHITextureHandle{ 0 } } );
    atomic<uint8>            bDone{ SW_FALSE };
    atomic<uint32>           deadCount{ 0 };
    thread                   reader( ThreadTestAccess::getKey(), "TestWorker", [&state, &bDone, &deadCount, anchor]()
    {
        while ( bDone.load( std::memory_order_acquire ) == SW_FALSE )
        {
            if ( state.isLive( RHIViewableType::Buffer, anchor ) == false )
                deadCount.fetch_add( 1 );
        }
    } );
    for ( uint32 i = 0; i < 8000; ++i )
    {
        (void)state.registerBuffer( RHIBindlessResourceEntry{ RHIBufferHandle{ i + 2 }, RHITextureHandle{ 0 } } );
    }
    bDone.store( SW_TRUE, std::memory_order_release );
    reader.join();
    SW_EXPECT_EQUAL( 0u, deadCount.load() );
}

/**
 * @brief [RHIBindlessStateTest] 빌린 칸만 가리키는 자원을 놓아도 변경 값이 오른다
 * @details 변이: `releaseOwnedBy` 가 놓기 횟수를 올리지 않으면, 빌린 칸은 남아 표 시리얼이 그대로라 진다.
 */
SW_TEST_CASE( RHIBindlessStateTest, ReleasingAResourceWithOnlyBorrowedSlotsChangesTheSerial )
{
    RHIBindlessState<RHIBindlessResourceEntry, RHIBindlessResourceEntry, RHIBindlessResourceEntry> state;

    const RHIDescriptorIndex index = state.reserveTextureIndex();
    SW_EXPECT_TRUE( state.activateReservedTexture( index, RHIBindlessResourceEntry{ RHIBufferHandle{ 0 }, RHITextureHandle{ 7 } } ) );
    const uint64 serial = state.findChangeSerial();

    state.releaseOwnedBy( RHITextureHandle{ 7 } );
    SW_EXPECT_TRUE( state.isLive( RHIViewableType::Texture, index ) ); // 빌린 칸은 남는다
    SW_EXPECT_TRUE( serial < state.findChangeSerial() );

    const uint64 afterTexture = state.findChangeSerial();
    state.releaseOwnedBy( RHIBufferHandle{ 9 } );
    SW_EXPECT_TRUE( afterTexture < state.findChangeSerial() );
}

SW_TEST_FILE_END()
