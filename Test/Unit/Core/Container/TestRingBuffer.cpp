// RingBuffer 정책마다 — 단일 스레드(덮어쓰기 · 첨자 · 순회), 단일 생산자 · 단일 소비자(넘치면 거절 · 감김 · 두 스레드), seqlock(덮어쓰기 · 찢어진 값 건너뛰기).
#include "pch.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/vector.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestRingBuffer )

using namespace sw;

namespace
{
    struct RingBufferTestInternal
    {
        using SampleRing = RingBuffer<float32, kRingDynamicCapacity, RingThreading::SingleProducerSingleConsumer>;

        static constexpr uint32 kSeqlockCapacity = 64;
        // 용량 2 에 쓰기 8 개면 번호가 2 차이 나는 쓰기(같은 칸)가 늘 함께 돈다. 값이 넓을수록 겹치는 구간이 길다.
        static constexpr uint32 kLapCapacity    = 2;
        static constexpr uint32 kLapThreadCount = 8;
        static constexpr uint32 kLapPushCount   = 50000;

        /** @brief 모든 낱말이 같은 값입니다. 다른 낱말이 하나라도 있으면 두 쓰기가 섞인 값입니다. */
        struct WideCheckedValue
        {
            uint64 _arrWord[16]{};

            bool isTorn() const
            {
                for ( const uint64 word : _arrWord )
                {
                    if ( word != _arrWord[0] )
                        return true;
                }
                return false;
            }
        };

        /** @brief (생산자 스레드) 0, 1, 2 … 를 @p totalSample 개까지 @p chunk 개씩 넣는다. 가득 차면 빈 자리가 날 때까지 다시 넣는다. */
        static void produceSequence( SampleRing* pRing, uint32 totalSample, uint32 chunk )
        {
            vector<float32> listChunk( chunk );
            uint32          sent = 0;
            while ( sent < totalSample )
            {
                const uint32 count = totalSample - sent < chunk ? totalSample - sent : chunk;
                for ( uint32 offset = 0; offset < count; ++offset )
                {
                    listChunk[offset] = static_cast<float32>( sent + offset );
                }
                uint32 pushed = 0;
                while ( pushed < count )
                {
                    pushed += pRing->push( vector_reference<const float32>( listChunk.data() + pushed, count - pushed ) );
                }
                sent += count;
            }
        }
    };
} // namespace

SW_TEST_CASE( RingBufferTest, OverwritesOldestWhenFull )
{
    RingBuffer<int32, 4> ring;
    SW_EXPECT_TRUE( ring.empty() );
    for ( int32 value = 1; value <= 6; ++value )
    {
        ring.push( value );
    }
    SW_REQUIRE_EQUAL( 4u, ring.size() );
    SW_EXPECT_TRUE( ring.full() );
    SW_EXPECT_EQUAL( 3, ring.front() ); // 1, 2 는 덮였다
    SW_EXPECT_EQUAL( 6, ring.back() );
    SW_EXPECT_EQUAL( 4, ring[1] );

    int32 expected = 3;
    for ( const int32 value : ring )
    {
        SW_EXPECT_EQUAL( expected, value );
        ++expected;
    }
    SW_EXPECT_EQUAL( 7, expected );
}

/** @brief [RingBufferTest] 감긴 링의 반복자는 번호로 임의 접근하고(`internal::IndexIterator`), 가변 반복자는 const 반복자로 바뀐다. */
SW_TEST_CASE( RingBufferTest, IteratorRandomAccessAfterWrap )
{
    RingBuffer<int32, 4> ring;
    for ( int32 value = 1; value <= 6; ++value )
    {
        ring.push( value ); // 3, 4, 5, 6 이 남고 시작 칸은 2 번이다
    }
    RingBuffer<int32, 4>::iterator first = ring.begin();
    SW_EXPECT_EQUAL( 4, static_cast<int32>( ring.end() - first ) );
    SW_EXPECT_EQUAL( 5, first[2] );
    SW_EXPECT_EQUAL( 6, *( first + 3 ) );
    first += 3;
    *first = 60;
    SW_EXPECT_EQUAL( 60, ring.back() );

    const RingBuffer<int32, 4>&                ringView = ring;
    const RingBuffer<int32, 4>::const_iterator last     = ring.end();
    SW_EXPECT_TRUE( last == ringView.end() );
    SW_EXPECT_EQUAL( 60, *( last - 1 ) );
}

SW_TEST_CASE( RingBufferTest, PopFrontAndClear )
{
    RingBuffer<int32, 2> ring;
    ring.push( 10 );
    ring.push( 20 );
    ring.popFront();
    SW_REQUIRE_EQUAL( 1u, ring.size() );
    SW_EXPECT_EQUAL( 20, ring.front() );
    ring.push( 30 ); // 시작이 한 칸 밀린 뒤에도 감겨 들어간다
    SW_EXPECT_EQUAL( 20, ring[0] );
    SW_EXPECT_EQUAL( 30, ring[1] );
    ring.clear();
    SW_EXPECT_TRUE( ring.empty() );
    SW_EXPECT_TRUE( ring.begin() == ring.end() );
}

/** @brief [RingBufferTest] 실행 중 용량을 정하는 링은 2의 거듭제곱이 아닌 용량에서도 오래된 칸부터 덮고, 용량 0 이면 쌓지 않는다. */
SW_TEST_CASE( RingBufferTest, DynamicCapacityOverwritesOldest )
{
    RingBuffer<int32, kRingDynamicCapacity> ring;
    ring.push( 1 ); // initialize 전 용량 0 은 끔이다
    SW_EXPECT_TRUE( ring.empty() );

    ring.initialize( 3 );
    for ( int32 value = 1; value <= 5; ++value )
    {
        ring.push( value );
    }
    SW_REQUIRE_EQUAL( 3u, ring.getCapacity() );
    SW_REQUIRE_EQUAL( 3u, ring.size() );
    SW_EXPECT_EQUAL( 3, ring[0] );
    SW_EXPECT_EQUAL( 4, ring[1] );
    SW_EXPECT_EQUAL( 5, ring[2] );
}

/**
 * @brief [RingBufferTest] 지연선 꼴: `fill` 한 링에서 `ring[size - delay]` 를 읽고 `push` 하면 `delay` 번 전에 넣은 값이 나온다(용량이 2 의 거듭제곱이 아니어도).
 * @details 오디오 지연선(콤 · 올패스 · 사전 지연 · 지연 효과)이 쓰는 꼴이다. 처음 `delay` 번은 채운 값(0)이 나온다.
 */
SW_TEST_CASE( RingBufferTest, FilledRingActsAsDelayLine )
{
    constexpr uint32                        kCapacity = 5;
    RingBuffer<int32, kRingDynamicCapacity> ring;
    ring.initialize( kCapacity );
    ring.fill( 0 );
    SW_REQUIRE_EQUAL( kCapacity, ring.size() );
    SW_EXPECT_TRUE( ring.full() );

    constexpr uint32 kDelay = 3;
    for ( int32 tick = 1; tick <= 12; ++tick )
    {
        const int32 delayed = ring[ring.size() - kDelay];
        ring.push( tick );
        SW_EXPECT_EQUAL( tick > static_cast<int32>( kDelay ) ? tick - static_cast<int32>( kDelay ) : 0, delayed );
    }

    // 가장 오래된 값을 읽고 넣는 쪽(`front` 후 `push`)은 용량만큼의 지연이다.
    SW_EXPECT_EQUAL( 8, ring.front() );
    ring.fill( 7 );
    SW_EXPECT_EQUAL( 7, ring.front() );
    SW_EXPECT_EQUAL( 7, ring.back() );
}

/** @brief [RingBufferTest] `resize` 는 줄이면 가장 새 값부터 버리고 늘리면 `T{}` 를 새것 쪽에 붙인다(감긴 링에서도). */
SW_TEST_CASE( RingBufferTest, ResizeKeepsOldestAndAppendsDefaults )
{
    RingBuffer<int32, 4> ring;
    for ( int32 value = 1; value <= 6; ++value )
    {
        ring.push( value ); // 3 4 5 6 (시작이 감겼다)
    }
    ring.resize( 2 );
    SW_REQUIRE_EQUAL( 2u, ring.size() );
    SW_EXPECT_EQUAL( 3, ring[0] );
    SW_EXPECT_EQUAL( 4, ring[1] );

    ring.resize( 4 );
    SW_REQUIRE_EQUAL( 4u, ring.size() );
    SW_EXPECT_EQUAL( 4, ring[1] );
    SW_EXPECT_EQUAL( 0, ring[2] );
    SW_EXPECT_EQUAL( 0, ring[3] );
}

/** @brief [RingBufferTest] (SPSC) 용량은 2의 거듭제곱으로 오르고, 빈 링은 아무것도 꺼내지 않는다. */
SW_TEST_CASE( RingBufferTest, ProducerConsumerEmptyPopsNothing )
{
    RingBufferTestInternal::SampleRing ring( 6 );
    SW_EXPECT_EQUAL( 8u, ring.capacity() );
    SW_EXPECT_EQUAL( 0u, ring.size() );
    SW_EXPECT_TRUE( ring.empty() );

    float32 arrOut[4] = { -1.0f, -1.0f, -1.0f, -1.0f };
    SW_EXPECT_EQUAL( 0u, ring.pop( arrOut ) );
    SW_EXPECT_EQUAL( -1.0f, arrOut[0] ); // 꺼낼 것이 없으면 받는 쪽을 건드리지 않는다
}

/** @brief [RingBufferTest] (SPSC) 가득 차면 빈 자리만큼만 넣고, 꺼낸 만큼 다시 들어간다. 고정 용량도 같다. */
SW_TEST_CASE( RingBufferTest, ProducerConsumerFullPushesOnlyFreeRoom )
{
    RingBuffer<float32, 4, RingThreading::SingleProducerSingleConsumer> ring;
    const float32                                                       arrIn[6] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
    SW_EXPECT_EQUAL( 4u, ring.push( arrIn ) );
    SW_EXPECT_EQUAL( 0u, ring.capacity() - ring.size() );
    SW_EXPECT_EQUAL( 0u, ring.push( arrIn ) );

    float32 arrOut[1] = {};
    SW_EXPECT_EQUAL( 1u, ring.pop( arrOut ) );
    SW_EXPECT_EQUAL( 1.0f, arrOut[0] );
    SW_EXPECT_EQUAL( 1u, ring.push( vector_reference<const float32>( arrIn + 4, 2 ) ) ); // 한 칸만 비었다
    SW_EXPECT_EQUAL( 4u, ring.size() );
}

/**
 * @brief [RingBufferTest] (SPSC) 바깥 소비자 계약: 위치는 늘기만 하는 uint32, 칸은 `data()[위치 & (용량 - 1)]`, 읽기 위치를 늘리면 그만큼 자리가 난다.
 * @details 웹 워클릿(Engine/Audio/Web/WebAudioBackend.js)이 주소만 받아 이 규칙으로 읽는다. JS 쪽은 `Scripts/verify/tests/test_web_audio_ring.py` 가 같은 규칙으로 돌린다.
 */
SW_TEST_CASE( RingBufferTest, ExternalConsumerReadsByPositionMask )
{
    RingBufferTestInternal::SampleRing ring( 8 );
    const float32                      arrIn[6] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
    uint32* const                      pRead    = ring.getReadIndexAddress();
    uint32* const                      pWrite   = ring.getWriteIndexAddress();
    for ( uint32 round = 0; round < 3; ++round )
    {
        SW_REQUIRE_EQUAL( 6u, ring.push( arrIn ) );
        SW_EXPECT_EQUAL( 6u, *pWrite - *pRead );
        for ( uint32 offset = 0; offset < 6; ++offset )
        {
            SW_EXPECT_EQUAL( arrIn[offset], ring.data()[( *pRead + offset ) & ( ring.capacity() - 1 )] );
        }
        *pRead += 6;
        SW_EXPECT_EQUAL( 0u, ring.size() );
    }
}

/** @brief [RingBufferTest] (SPSC) 끝을 넘어 감겨도 넣은 순서대로 나온다(묶음이 배열 끝에서 갈린다). */
SW_TEST_CASE( RingBufferTest, ProducerConsumerWrapKeepsOrder )
{
    RingBufferTestInternal::SampleRing ring( 8 );
    float32                            nextIn  = 0.0f;
    float32                            nextOut = 0.0f;
    for ( int32 round = 0; round < 20; ++round )
    {
        float32 arrIn[5] = {};
        for ( float32& sample : arrIn )
        {
            sample = nextIn;
            nextIn += 1.0f;
        }
        SW_REQUIRE_EQUAL( 5u, ring.push( arrIn ) );
        float32 arrOut[5] = {};
        SW_REQUIRE_EQUAL( 5u, ring.pop( arrOut ) );
        for ( const float32 sample : arrOut )
        {
            SW_REQUIRE_EQUAL( nextOut, sample );
            nextOut += 1.0f;
        }
    }
    SW_EXPECT_EQUAL( 0u, ring.size() );
}

/** @brief [RingBufferTest] (SPSC) 생산자 · 소비자 스레드가 동시에 돌아도 값이 빠지거나 겹치지 않는다(믹서 스레드 → 워클릿 모양). */
SW_TEST_CASE( RingBufferTest, ProducerConsumerThreadsKeepSequence )
{
    constexpr uint32                   kTotalSample = 1u << 18;
    constexpr uint32                   kChunk       = 96; // 용량(256)의 약수가 아니라 묶음이 끝에서 갈린다
    RingBufferTestInternal::SampleRing ring( 256 );
    sw::thread                         producer( ThreadTestAccess::getKey(), "TestWorker", &RingBufferTestInternal::produceSequence, &ring, kTotalSample, kChunk );

    vector<float32> listOut( 64 );
    uint32          received = 0;
    uint32          mismatch = 0;
    while ( received < kTotalSample )
    {
        const uint32 popped = ring.pop( listOut );
        for ( uint32 offset = 0; offset < popped; ++offset )
        {
            if ( listOut[offset] != static_cast<float32>( received + offset ) )
                ++mismatch;
        }
        received += popped;
    }
    producer.join();
    SW_EXPECT_EQUAL( 0u, mismatch );
    SW_EXPECT_EQUAL( 0u, ring.size() );
}

/** @brief [RingBufferTest] (seqlock) 넘치면 가장 오래된 값부터 덮고, 남은 값을 오래된 것부터 넘긴다 */
SW_TEST_CASE( RingBufferTest, SeqlockOverflowKeepsTheNewestValuesInOrder )
{
    using Internal = RingBufferTestInternal;
    RingBuffer<uint64, Internal::kSeqlockCapacity, RingThreading::SeqlockSingleWriter> ring;
    constexpr uint64                                                                   kExtra = 10;
    for ( uint64 valueIndex = 0; valueIndex < Internal::kSeqlockCapacity + kExtra; ++valueIndex )
    {
        ring.push( valueIndex );
    }
    vector<uint64> listValue;
    ring.forEach( [&]( const uint64 value )
    { listValue.push_back( value ); } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( Internal::kSeqlockCapacity ), listValue.size() );
    SW_EXPECT_EQUAL( kExtra, listValue.front() );
    SW_EXPECT_EQUAL( Internal::kSeqlockCapacity + kExtra - 1, listValue.back() );

    ring.clear();
    uint32 countAfterClear = 0;
    ring.forEach( [&]( const uint64 )
    { ++countAfterClear; } );
    SW_EXPECT_EQUAL( 0u, countAfterClear );
}

/**
 * @brief [RingBufferTest] (seqlock) 여러 스레드가 바퀴를 겹쳐 넣는 동안 읽어도 두 쓰기가 섞인 값을 넘기지 않는다
 * @details 한 바퀴 차이 나는 두 쓰기가 한 칸에 함께 들어가는 경우를 만든다. 칸을 잡지 않고 쓰면 먼저 끝난 쪽의 끝 스탬프가 뒤 쓰기의 낱말 위에 남아
 *          읽는 쪽의 앞뒤 스탬프 확인을 통과한다.
 */
SW_TEST_CASE( RingBufferTest, SeqlockReaderNeverSeesTornValuesWhileWritersPush )
{
    using Internal = RingBufferTestInternal;
    using LapRing  = RingBuffer<Internal::WideCheckedValue, Internal::kLapCapacity, RingThreading::SeqlockMultipleWriters>;
    LapRing             ring;
    atomic<uint32>      writerDoneCount{ 0 };
    vector<thread> listThread;
    for ( uint32 threadIndex = 0; threadIndex < Internal::kLapThreadCount; ++threadIndex )
    {
        listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&ring, &writerDoneCount, threadIndex]()
        {
            for ( uint32 pushIndex = 0; pushIndex < Internal::kLapPushCount; ++pushIndex )
            {
                Internal::WideCheckedValue value;
                for ( uint64& word : value._arrWord )
                {
                    word = ( static_cast<uint64>( threadIndex ) << 32 ) | pushIndex;
                }
                ring.push( value );
            }
            writerDoneCount.fetch_add( 1 );
        } );
    }
    uint32 tornCount = 0;
    while ( writerDoneCount.load() < Internal::kLapThreadCount )
    {
        ring.forEach( [&]( const Internal::WideCheckedValue& value )
        {
            if ( value.isTorn() )
                ++tornCount;
        } );
    }
    for ( thread& worker : listThread )
    {
        worker.join();
    }
    SW_EXPECT_EQUAL( 0u, tornCount );

    // 겹친 쓰기가 버린 칸이 쓰는 중으로 남지 않았다: 혼자 넣으면 용량만큼 차례대로 읽힌다.
    for ( uint64 valueIndex = 0; valueIndex < Internal::kLapCapacity; ++valueIndex )
    {
        Internal::WideCheckedValue value;
        for ( uint64& word : value._arrWord )
        {
            word = ~valueIndex;
        }
        ring.push( value );
    }
    vector<uint64> listFirstWord;
    ring.forEach( [&]( const Internal::WideCheckedValue& value )
    { listFirstWord.push_back( value._arrWord[0] ); } );
    SW_REQUIRE_EQUAL( static_cast<size_t>( Internal::kLapCapacity ), listFirstWord.size() );
    for ( uint64 valueIndex = 0; valueIndex < Internal::kLapCapacity; ++valueIndex )
    {
        SW_EXPECT_EQUAL( ~valueIndex, listFirstWord[valueIndex] );
    }
}

SW_TEST_FILE_END()
