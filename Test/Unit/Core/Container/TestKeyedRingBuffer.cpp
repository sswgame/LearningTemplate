#include "pch.h"

#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/vector.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestKeyedRingBuffer )

// 단조 키 정책(MonotonicRingKey) — 키 전체로 찾기(덮인 칸은 없다), 들어 있는 수 · 가장 새 키 · 들 수 있는 가장 오래된 키, 지우기, 비우기는 값(버퍼)을 남긴다,
// 빈 표시는 찾지 못한다, 고정 용량은 마스크로 칸을 고른다. 감기는 키(NetSequence)는 Test/Unit/Foundation/Network/Connection/TestSequenceRing.cpp 가 본다.

using namespace sw;

/**
 * @brief [KeyedRingBufferTest] 한 바퀴 뒤의 키가 덮은 칸은 없다고 하고, 들어 있는 수 · 가장 새 키 · 가장 오래된 키가 따라온다
 */
SW_TEST_CASE( KeyedRingBufferTest, OverwrittenKeysAreForgotten )
{
    KeyedRingBuffer<int32> buffer;
    SW_EXPECT_NULL( buffer.find( 0 ) ); // 칸을 잡기 전
    SW_EXPECT_EQUAL( 0, buffer.getCapacity() );
    buffer.initialize( 4 );
    for ( uint32 tick = 0; tick < 6; ++tick )
    {
        buffer.acquire( tick ) = static_cast<int32>( tick ) * 10;
    }
    SW_EXPECT_NULL( buffer.find( 0 ) ); // 4 가 덮었다
    SW_EXPECT_NULL( buffer.find( 1 ) ); // 5 가 덮었다
    SW_REQUIRE_NOT_NULL( buffer.find( 5 ) );
    SW_EXPECT_EQUAL( 50, *buffer.find( 5 ) );
    SW_EXPECT_FALSE( buffer.contains( 9 ) ); // 5 와 같은 칸이지만 다른 키
    SW_EXPECT_EQUAL( 4, buffer.getCount() );
    SW_EXPECT_EQUAL( 5u, buffer.getNewest() );
    SW_EXPECT_EQUAL( 2u, buffer.computeOldest() );

    buffer.acquire( 3 ) = 31; // 들어 있는 키를 다시 넣어도 수 · 가장 새 키는 그대로
    SW_EXPECT_EQUAL( 31, *buffer.find( 3 ) );
    SW_EXPECT_EQUAL( 4, buffer.getCount() );
    SW_EXPECT_EQUAL( 5u, buffer.getNewest() );
    buffer.acquire( 1 ) = 11; // 옛 키가 5 의 칸을 덮어도 가장 새 키는 줄지 않는다
    SW_EXPECT_NULL( buffer.find( 5 ) );
    SW_EXPECT_EQUAL( 5u, buffer.getNewest() );
    SW_EXPECT_EQUAL( 4, buffer.getCount() );
}

/**
 * @brief [KeyedRingBufferTest] 지우기는 그 키만, 비우기는 키만 잊고 값은 칸에 남긴다. acquire 는 옛 값을 비우지 않는다(버퍼 다시 쓰기)
 */
SW_TEST_CASE( KeyedRingBufferTest, RemoveAndResetForgetKeysButKeepSlotValues )
{
    KeyedRingBuffer<vector<int32>> buffer;
    buffer.initialize( 2 );
    buffer.acquire( 7 ).push_back( 1 );
    buffer.remove( 9 ); // 같은 칸, 다른 키라 그대로
    SW_EXPECT_TRUE( buffer.contains( 7 ) );
    buffer.remove( 7 );
    SW_EXPECT_FALSE( buffer.contains( 7 ) );
    SW_EXPECT_EQUAL( 0, buffer.getCount() );
    SW_EXPECT_EQUAL( 7u, buffer.getNewest() ); // 지워도 가장 새 키는 그대로

    buffer.acquire( 8 ).push_back( 2 );
    buffer.reset();
    SW_EXPECT_FALSE( buffer.hasNewest() );
    SW_EXPECT_EQUAL( 0, buffer.getCount() );
    SW_EXPECT_NULL( buffer.find( 8 ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( buffer.acquire( 10 ).size() ) ); // 8 의 칸에 옛 값이 남아 있다
    SW_EXPECT_EQUAL( 1, static_cast<int32>( buffer.acquire( 11 ).size() ) ); // 7 의 칸
}

/**
 * @brief [KeyedRingBufferTest] 빈 칸 표시(kEmpty)는 넣어도 찾지 못하고 수에 들지 않는다
 */
SW_TEST_CASE( KeyedRingBufferTest, EmptyMarkerIsNeverFound )
{
    KeyedRingBuffer<int32> buffer;
    buffer.initialize( 4 );
    SW_EXPECT_NULL( buffer.find( KeyedRingBuffer<int32>::kEmpty ) );
    buffer.acquire( KeyedRingBuffer<int32>::kEmpty ) = 1;
    SW_EXPECT_NULL( buffer.find( KeyedRingBuffer<int32>::kEmpty ) );
    SW_EXPECT_EQUAL( 0, buffer.getCount() );
    buffer.acquire( 3 ) = 2; // kEmpty 와 같은 칸(0xFFFFFFFF % 4 = 3)
    SW_EXPECT_EQUAL( 1, buffer.getCount() );
}

/**
 * @brief [KeyedRingBufferTest] 고정 용량은 형식이 칸을 만들고(initialize 없음) 마스크로 칸을 고른다. 결과는 실행 중 용량과 같다
 */
SW_TEST_CASE( KeyedRingBufferTest, FixedCapacityMatchesDynamic )
{
    KeyedRingBuffer<int32, MonotonicRingKey, 4> buffer;
    SW_EXPECT_EQUAL( 4, buffer.getCapacity() );
    for ( uint32 tick = 0; tick < 6; ++tick )
    {
        buffer.acquire( tick ) = static_cast<int32>( tick );
    }
    SW_EXPECT_NULL( buffer.find( 1 ) );
    SW_REQUIRE_NOT_NULL( buffer.find( 5 ) );
    SW_EXPECT_EQUAL( 5, *buffer.find( 5 ) );
    SW_EXPECT_EQUAL( 4, buffer.getCount() );
    SW_EXPECT_EQUAL( 2u, buffer.computeOldest() );
}

SW_TEST_FILE_END()
