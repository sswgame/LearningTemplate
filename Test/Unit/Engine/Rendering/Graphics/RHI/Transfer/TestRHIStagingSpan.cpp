/**
 * @file TestRHIStagingSpan.cpp
 * @brief 스테이징 구간(`RHIStagingSpan`)이 이동 전용 소유 형식으로 한 번만 돌아가는가 — 돌려주지 않으면 소멸자가 `free` 하고, 옛 세대 구간은 새 링을 건드리지 않는다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Transfer/RHIStagingAllocator.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <utility>

SW_TEST_FILE_BEGIN( TestRHIStagingSpan )

using namespace sw;

namespace
{
    struct RHIStagingAllocatorTestAccess
    {
        static constexpr const utf8* kAllocate = "allocate";

        /** @brief 아직 돌려받지 않은 구간 수입니다(시리얼을 붙였지만 워터마크가 아직 지나지 않은 구간과 단독 구간 포함). */
        static uint32 getLiveCount( RHIStagingAllocator& allocator ) { return test::ReflectedFieldRead::read<uint32>( allocator, "_liveCount" ); }
        static RHIStagingAllocateResult allocate( RHIStagingAllocator& self, uint64 sizeBytes, uint64 completedSerial, RHIStagingSpan& outSpan ) { return test::ReflectedMethod<RHIStagingAllocateResult( uint64, uint64, RHIStagingSpan& )>::call( self, kAllocate, sizeBytes, completedSerial, outSpan ); }
    };
} // namespace

/**
 * @brief [RHIStagingSpanTest] 돌려주지 않은 구간은 소멸자가 돌려주고, 옮긴 구간은 한 번만 돌아간다
 * @details 변이: 소멸자의 `free` 를 빼면(옛 평범한 구조체) 산 구간 수가 1 로 남아 첫 단언이 지고, 이동 뒤 원본을 비우지 않으면 두 번 돌려줘 둘째 묶음이 진다.
 */
SW_TEST_CASE( RHIStagingSpanTest, DroppedSpanIsFreedAndMovedSpanFreesOnce )
{
    RHIStagingAllocator allocator;
    allocator.initialize( 4096, 256, 0 );
    {
        RHIStagingSpan span;
        SW_REQUIRE_TRUE( RHIStagingAllocatorTestAccess::allocate( allocator, 512, 0, span ) == RHIStagingAllocateResult::Allocated );
        SW_EXPECT_TRUE( span.isValid() );
        SW_EXPECT_EQUAL( 1u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );
    }
    SW_EXPECT_EQUAL( 0u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );

    RHIStagingSpan first;
    SW_REQUIRE_TRUE( RHIStagingAllocatorTestAccess::allocate( allocator, 512, 0, first ) == RHIStagingAllocateResult::Allocated );
    RHIStagingSpan moved = std::move( first );
    SW_EXPECT_FALSE( first.isValid() ); // NOLINT(bugprone-use-after-move): 이동 뒤 비었는지가 테스트 대상이다
    SW_EXPECT_TRUE( moved.isValid() );
    allocator.free( std::move( moved ) );
    SW_EXPECT_FALSE( moved.isValid() ); // NOLINT(bugprone-use-after-move): 돌려준 뒤 비었는지가 테스트 대상이다
    SW_EXPECT_EQUAL( 0u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );
}

/**
 * @brief [RHIStagingSpanTest] 시리얼을 붙인 구간은 워터마크가 지나야 돌아오고, 구간 값은 그 뒤 비어 있다
 * @details 변이: `markSubmitted` 가 구간을 비우지 않으면 범위를 벗어날 때 소멸자가 한 번 더 돌려줘 산 구간 수가 어긋난다.
 */
SW_TEST_CASE( RHIStagingSpanTest, SubmittedSpanReturnsAfterTheWatermark )
{
    RHIStagingAllocator allocator;
    allocator.initialize( 4096, 256, 0 );
    {
        RHIStagingSpan span;
        SW_REQUIRE_TRUE( RHIStagingAllocatorTestAccess::allocate( allocator, 256, 0, span ) == RHIStagingAllocateResult::Allocated );
        allocator.markSubmitted( std::move( span ), 7 );
        SW_EXPECT_FALSE( span.isValid() ); // NOLINT(bugprone-use-after-move): 넘긴 뒤 비었는지가 테스트 대상이다
    }
    SW_EXPECT_EQUAL( 1u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );
    allocator.freeCompleted( 6 );
    SW_EXPECT_EQUAL( 1u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );
    allocator.freeCompleted( 7 );
    SW_EXPECT_EQUAL( 0u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );
}

/**
 * @brief [RHIStagingSpanTest] 할당기를 다시 세운 뒤 사라지는 옛 구간은 새 링의 산 구간을 건드리지 않는다
 * @details 변이: 세대 대조를 빼면 옛 구간의 소멸자가 새 링의 같은 자리를 돌려줘 산 구간 수가 0 이 된다.
 */
SW_TEST_CASE( RHIStagingSpanTest, SpanFromAnEarlierGenerationIsDropped )
{
    RHIStagingAllocator allocator;
    allocator.initialize( 4096, 256, 0 );
    RHIStagingSpan stale;
    SW_REQUIRE_TRUE( RHIStagingAllocatorTestAccess::allocate( allocator, 256, 0, stale ) == RHIStagingAllocateResult::Allocated );
    allocator.shutdown();
    allocator.initialize( 4096, 256, 0 );
    RHIStagingSpan fresh;
    SW_REQUIRE_TRUE( RHIStagingAllocatorTestAccess::allocate( allocator, 256, 0, fresh ) == RHIStagingAllocateResult::Allocated );
    SW_EXPECT_EQUAL( stale.getOffsetBytes(), fresh.getOffsetBytes() );
    stale = RHIStagingSpan{};
    SW_EXPECT_EQUAL( 1u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );
    allocator.free( std::move( fresh ) );
    SW_EXPECT_EQUAL( 0u, RHIStagingAllocatorTestAccess::getLiveCount( allocator ) );
}

/**
 * @brief [RHIStagingReservationTest] 예약은 남긴 시각부터 예약 시간 동안만 막고, 끝난 뒤에도 지우기 전까지는 남아 있다
 * @details 변이: `arm` 이 예약 시간을 더하지 않으면 둘째 단언이 지고, `clear` 가 값을 비우지 않으면 마지막 단언이 진다.
 */
SW_TEST_CASE( RHIStagingReservationTest, BlocksForItsDurationAndStaysArmedUntilCleared )
{
    const Duration             duration = Duration::fromMilliseconds( 10 );
    const MonotonicNanoseconds start{};
    RHIStagingReservation      reservation;
    reservation.initialize( duration );
    SW_EXPECT_FALSE( reservation.isArmed() );
    reservation.arm( start );
    SW_EXPECT_TRUE( reservation.isBlocking( start ) );
    SW_EXPECT_FALSE( reservation.isBlocking( start + duration ) );
    SW_EXPECT_TRUE( reservation.isArmed() );
    reservation.clear();
    SW_EXPECT_FALSE( reservation.isArmed() );
}

SW_TEST_FILE_END()
