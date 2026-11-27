/**
 * @file TestConcurrentRingBuffer.cpp
 * @brief ConcurrentRingBuffer — 넘치면 오래된 값부터 버리는지, 여러 스레드가 넣는 동안 읽어도 찢어진 값을 넘기지 않는지.
 */
#include "pch.h"

#include "Core/Concurrency/ConcurrentRingBuffer.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include <thread>

namespace
{
    struct ConcurrentRingBufferTestInternal
    {
        static constexpr uint32 kCapacity    = 64;
        static constexpr uint32 kThreadCount = 4;
        static constexpr uint32 kPushCount   = 20000;

        /** @brief 두 칸이 서로 맞는지로 찢어진 값을 알아보는 값입니다. */
        struct CheckedValue
        {
            uint64 _value{ 0 };
            uint64 _inverse{ ~0ull };
        };
    };
} // namespace

/**
 * @brief [ConcurrentRingBufferTest] 넘치면 가장 오래된 값부터 덮고, 남은 값을 오래된 것부터 넘긴다
 */
SW_TEST_CASE( ConcurrentRingBufferTest, OverflowKeepsTheNewestValuesInOrder )
{
    using Internal = ConcurrentRingBufferTestInternal;
    sw::ConcurrentRingBuffer<uint64, Internal::kCapacity, sw::RingWriters::Single> ring;
    constexpr uint64                                                               kExtra = 10;
    for ( uint64 valueIndex = 0; valueIndex < Internal::kCapacity + kExtra; ++valueIndex )
    {
        ring.push( valueIndex );
    }
    sw::vector<uint64> listValue;
    ring.forEach( [&]( const uint64 value )
    { listValue.push_back( value ); } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( Internal::kCapacity ), listValue.size() );
    SW_EXPECT_EQUAL( kExtra, listValue.front() );
    SW_EXPECT_EQUAL( Internal::kCapacity + kExtra - 1, listValue.back() );

    ring.clear();
    uint32 countAfterClear = 0;
    ring.forEach( [&]( const uint64 )
    { ++countAfterClear; } );
    SW_EXPECT_EQUAL( 0u, countAfterClear );
}

/**
 * @brief [ConcurrentRingBufferTest] 여러 스레드가 넣는 동안 읽어도 덮이는 중인 칸은 건너뛰어 찢어진 값을 넘기지 않는다
 */
SW_TEST_CASE( ConcurrentRingBufferTest, ReaderNeverSeesTornValuesWhileWritersPush )
{
    using Internal = ConcurrentRingBufferTestInternal;
    sw::ConcurrentRingBuffer<Internal::CheckedValue, Internal::kCapacity, sw::RingWriters::Multiple> ring;
    sw::atomic<uint32>                                                                               writerDoneCount{ 0 };
    sw::vector<std::thread>                                                                          listThread;
    for ( uint32 threadIndex = 0; threadIndex < Internal::kThreadCount; ++threadIndex )
    {
        listThread.emplace_back( [&ring, &writerDoneCount, threadIndex]()
        {
            for ( uint32 pushIndex = 0; pushIndex < Internal::kPushCount; ++pushIndex )
            {
                Internal::CheckedValue value;
                value._value   = ( static_cast<uint64>( threadIndex ) << 32 ) | pushIndex;
                value._inverse = ~value._value;
                ring.push( value );
            }
            writerDoneCount.fetch_add( 1 );
        } );
    }
    uint32 tornCount = 0;
    while ( writerDoneCount.load() < Internal::kThreadCount )
    {
        ring.forEach( [&]( const Internal::CheckedValue& value )
        {
            if ( value._inverse != ~value._value )
                ++tornCount;
        } );
    }
    for ( std::thread& thread : listThread )
    {
        thread.join();
    }
    SW_EXPECT_EQUAL( 0u, tornCount );

    uint32 countAfterJoin = 0;
    ring.forEach( [&]( const Internal::CheckedValue& )
    { ++countAfterJoin; } );
    SW_EXPECT_EQUAL( Internal::kCapacity, countAfterJoin );
}
