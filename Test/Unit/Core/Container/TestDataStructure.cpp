// 자료 구조 — DynamicBitset(연산 · 시프트 · 크기 다른 연산 거절 · parse · 블록 경계 모델 비교), ConcurrentQueue(단일 생산자 · 다중 생산자 동시성), sw::array · map · set ·
// unordered_map · unordered_set(이종 조회 · 충돌 체인 지우기 · reserve · try_emplace) · deque · list, SpinLock, WorkStealingDeque, pair(EBO), vector 의 resize 성장, 예약 뒤 무할당 삽입 · 범위 구축(감사 C-9).
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/Queue/WorkStealingDeque.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/array.h"
#include "Core/Container/deque.h"
#include "Core/Container/map.h"
#include "Core/Container/pair.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Core/Container/HashCountingKey.h"

SW_TEST_FILE_BEGIN( TestDataStructure )

using namespace sw;

namespace
{
    struct EmptyTestHasher
    {
        size_t operator()( int32 element ) const noexcept
        {
            const uint32 hash = static_cast<uint32>( element ) * 2654435761u;
            return hash;
        }
    };

    struct EmptyTestEqual
    {
        bool operator()( int32 a, int32 b ) const noexcept { return a == b; }
    };

    /** @brief 생성자가 있어 레이아웃상 POD 가 아니고 꼬리 패딩 7 바이트가 있는 값입니다. */
    struct PairPaddedTestValue
    {
        int64 _wide;
        uint8 _narrow;

        PairPaddedTestValue()
            : _wide{ 0 }
            , _narrow{ 0 }
        {
        }
    };

    /**
     * @brief 모든 키를 같은 버킷으로 보내는 해시입니다.
     * @details 충돌 체인을 손으로 만들기 위한 것이다 — 실제 해시로는 어떤 체인이 생길지가
     *          운에 달려 있어서, swap-and-pop 이 고쳐야 하는 링크에 닿을지 보장할 수 없다.
     */
    struct AlwaysCollideHasher
    {
        size_t operator()( int32 ) const noexcept { return 0; }
    };

    using test::HashCountingKey;

    /** @brief '0' · '1' 리터럴을 비트셋으로 읽습니다. 읽기 실패는 테스트 실패입니다. */
    sw::DynamicBitset parseBits( const sw::string_view text )
    {
        sw::DynamicBitset value;
        SW_EXPECT_TRUE_MSG( sw::DynamicBitset::parse( text, value ), sw::string( text ) );
        return value;
    }

    /** @brief 비트 하나에 바이트 하나인 비교 모델(인덱스 0 이 가장 낮은 비트)을 '0' · '1' 문자열로 씁니다(맨 왼쪽이 가장 높은 비트). */
    sw::string modelBitsToString( const sw::vector<uint8>& listBit )
    {
        sw::string text;
        for ( size_t bitIndex = listBit.size(); bitIndex > 0; --bitIndex )
        {
            text += listBit[bitIndex - 1] != 0 ? '1' : '0';
        }
        return text;
    }

    /** @brief 비트셋이 모델과 같은지 봅니다 — 비트마다 test, 문자열, 개수(마지막 블록의 남는 비트가 0 인지까지). */
    void expectBitsetMatchesModel( const sw::DynamicBitset& bitset, const sw::vector<uint8>& listBit, const utf8* pWhat )
    {
        SW_REQUIRE_TRUE_MSG( static_cast<uint32>( listBit.size() ) == bitset.size(), pWhat );
        uint32 setCount = 0;
        bool   bSame    = true;
        for ( uint32 bitIndex = 0; bitIndex < bitset.size(); ++bitIndex )
        {
            setCount += listBit[bitIndex];
            bSame = bSame && ( bitset.test( bitIndex ) == ( listBit[bitIndex] != 0 ) );
        }
        SW_EXPECT_TRUE_MSG( bSame, pWhat );
        SW_EXPECT_TRUE_MSG( setCount == bitset.count(), pWhat );
        SW_EXPECT_TRUE_MSG( modelBitsToString( listBit ) == bitset.to_string(), pWhat );
    }

    /** @brief try_lock · unlock 을 단언 안에서 확인합니다. 잠금 상태를 단언 매크로 안에서 바꾸는 검사라 잠금 분석이 경로를 따라가지 못해 분석하지 않는다. */
    SW_NO_THREAD_SAFETY_ANALYSIS void expectSpinLockTryLock( sw::SpinLock& spinLock )
    {
        SW_EXPECT_TRUE( spinLock.try_lock() );
        SW_EXPECT_TRUE( spinLock.isLocked() );
        SW_EXPECT_FALSE( spinLock.try_lock() ); // 이미 잠김

        spinLock.unlock();
        SW_EXPECT_FALSE( spinLock.isLocked() );
    }
} // namespace

/**
 * @brief [DataStructureTest] DynamicBitset 기본
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetBasic )
{
    sw::DynamicBitset bitset( 100 );
    SW_EXPECT_EQUAL( 100u, bitset.size() );
    SW_EXPECT_TRUE( bitset.none() );
    SW_EXPECT_FALSE( bitset.any() );
    SW_EXPECT_FALSE( bitset.all() );

    bitset.set( 5 );
    bitset.set( 10 );
    SW_EXPECT_TRUE( bitset.test( 5 ) );
    SW_EXPECT_TRUE( bitset.test( 10 ) );
    SW_EXPECT_FALSE( bitset.test( 0 ) );
    SW_EXPECT_EQUAL( 2u, bitset.count() );
    SW_EXPECT_TRUE( bitset.any() );

    bitset.reset( 5 );
    SW_EXPECT_FALSE( bitset.test( 5 ) );
    SW_EXPECT_EQUAL( 1u, bitset.count() );

    bitset.flip( 10 );
    SW_EXPECT_FALSE( bitset.test( 10 ) );
    SW_EXPECT_TRUE( bitset.none() );
}

/**
 * @brief [DataStructureTest] 범위 밖 비트 쓰기 · 뒤집기는 아무것도 바꾸지 않고, 읽기는 false 다(배포본의 단언은 로그만 남기고 이어진다)
 * @details 예전에는 단언 뒤 그대로 써, 블록 안의 쓰지 않는 꼬리 비트가 켜지거나(값이 바뀐다) 블록 밖 힙을 썼다.
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetOutOfRangeAccessChangesNothing )
{
    sw::DynamicBitset bits( 3 );
    {
        sw::test::ScopedAssertCapture assertCapture;
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
        (void)bits.set( 5 );
        (void)bits.flip( 6 );
        SW_EXPECT_FALSE( bits.test( 5 ) );
    }
    SW_EXPECT_EQUAL( 0u, bits.count() ); // 꼬리 비트(5 · 6)가 켜지지 않았다
}

/**
 * @brief [DataStructureTest] DynamicBitset 연산
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetOperations )
{
    const sw::DynamicBitset bs1 = parseBits( "1010" );
    const sw::DynamicBitset bs2 = parseBits( "0110" );

    sw::DynamicBitset andResult = bs1 & bs2;
    SW_EXPECT_EQUAL( sw::string( "0010" ), andResult.to_string() );

    sw::DynamicBitset orResult = bs1 | bs2;
    SW_EXPECT_EQUAL( sw::string( "1110" ), orResult.to_string() );

    sw::DynamicBitset xorResult = bs1 ^ bs2;
    SW_EXPECT_EQUAL( sw::string( "1100" ), xorResult.to_string() );

    sw::DynamicBitset notResult = ~bs1;
    SW_EXPECT_EQUAL( sw::string( "0101" ), notResult.to_string() );
}

/**
 * @brief [DataStructureTest] DynamicBitset 리사이즈와 변환
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetResizeAndConversions )
{
    sw::DynamicBitset bs( 8, 0b10101010u );
    SW_EXPECT_EQUAL( 8u, bs.size() );
    SW_EXPECT_EQUAL( sw::string( "10101010" ), bs.to_string() );

    bs.resize( 16, true );
    SW_EXPECT_EQUAL( 16u, bs.size() );
    SW_EXPECT_TRUE( bs.test( 15 ) );

    bs.reserve( 128 );
    SW_EXPECT_TRUE( bs.capacity() >= 128u );

    bs.shrink_to_fit();
    sw::DynamicBitset bsShift = bs << 2;
    SW_EXPECT_EQUAL( bs.size(), bsShift.size() );

    sw::DynamicBitset bsRightShift = bs >> 2;
    SW_EXPECT_EQUAL( bs.size(), bsRightShift.size() );

    bs >>= 2;
    SW_EXPECT_EQUAL( 16u, bs.size() );
}

/**
 * @brief [DataStructureTest] DynamicBitset 64비트 이상 멀티 블록 시프트(<<=, >>=) 검증
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetMultiBlockShift )
{
    // 192비트 (3개 64비트 블록) 비트셋 생성
    sw::DynamicBitset bitset( 192 );
    bitset.set( 10 );
    bitset.set( 70 );
    bitset.set( 150 );

    SW_EXPECT_TRUE( bitset.test( 10 ) );
    SW_EXPECT_TRUE( bitset.test( 70 ) );
    SW_EXPECT_TRUE( bitset.test( 150 ) );
    SW_EXPECT_EQUAL( 3u, bitset.count() );

    // 1) 64비트 (정확히 1블록) 우측 시프트
    sw::DynamicBitset shifted64 = bitset >> 64;
    SW_EXPECT_FALSE( shifted64.test( 10 ) );
    SW_EXPECT_TRUE( shifted64.test( 6 ) );  // 70 - 64 = 6
    SW_EXPECT_TRUE( shifted64.test( 86 ) ); // 150 - 64 = 86
    SW_EXPECT_EQUAL( 2u, shifted64.count() );

    // 2) 128비트 (2블록) 우측 시프트
    sw::DynamicBitset shifted128 = bitset >> 128;
    SW_EXPECT_TRUE( shifted128.test( 22 ) ); // 150 - 128 = 22
    SW_EXPECT_EQUAL( 1u, shifted128.count() );

    // 3) 65비트 (1블록 + 1비트 복합) 우측 시프트
    sw::DynamicBitset shifted65 = bitset >> 65;
    SW_EXPECT_TRUE( shifted65.test( 5 ) );  // 70 - 65 = 5
    SW_EXPECT_TRUE( shifted65.test( 85 ) ); // 150 - 65 = 85
    SW_EXPECT_EQUAL( 2u, shifted65.count() );

    // 4) 64비트 좌측 시프트
    sw::DynamicBitset leftShifted64 = bitset << 64;
    SW_EXPECT_TRUE( leftShifted64.test( 74 ) );  // 10 + 64 = 74
    SW_EXPECT_TRUE( leftShifted64.test( 134 ) ); // 70 + 64 = 134
    SW_EXPECT_FALSE( leftShifted64.test( 10 ) );
    SW_EXPECT_EQUAL( 2u, leftShifted64.count() ); // 150 + 64 = 214 > 192 (truncated by size)
}

/**
 * @brief [DataStructureTest] 크기가 다른 DynamicBitset 의 &= · |= · ^= 는 단언하고 아무것도 바꾸지 않는다
 * @details 크기 검사가 없으면 짧은 쪽 블록 목록의 범위 밖을 읽는다(배포본에서 메모리 오류). Debug 의 단언은 가로채기 안에서 센다.
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetSizeMismatchLeavesTheTargetUnchanged )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 크기가 다른 연산은 단언 로그를 남기고 거절한다
    test::ScopedAssertCapture assertCapture;

    const sw::DynamicBitset shorter( 64 ); // 전부 0
    sw::DynamicBitset       target( 192 );
    target.set();
    const sw::DynamicBitset original = target;

    target &= shorter;
    SW_EXPECT_TRUE( target == original );
    target |= shorter;
    SW_EXPECT_TRUE( target == original );
    target ^= shorter;
    SW_EXPECT_TRUE( target == original );
    SW_EXPECT_EQUAL( 192u, target.size() );
    SW_EXPECT_EQUAL( 192u, target.count() );

    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 3u, assertCapture.getCount() );
}

/**
 * @brief [DataStructureTest] DynamicBitset 전체 커버리지
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetFullCoverage )
{
    sw::DynamicBitset emptySet;
    SW_EXPECT_TRUE( emptySet.empty() );

    sw::DynamicBitset bs( 8, 0xFFu );
    SW_EXPECT_EQUAL( 8u, bs.count() );

    const sw::DynamicBitset bsEqual1    = parseBits( "1100" );
    const sw::DynamicBitset bsEqual2    = parseBits( "1100" );
    const sw::DynamicBitset bsDifferent = parseBits( "1010" );

    SW_EXPECT_TRUE( bsEqual1 == bsEqual2 );
    SW_EXPECT_FALSE( bsEqual1 != bsEqual2 );
    SW_EXPECT_TRUE( bsDifferent != bsEqual1 );
    SW_EXPECT_TRUE( bsDifferent < bsEqual1 );

    sw::DynamicBitset bsAll( 8 );
    bsAll.set();
    SW_EXPECT_TRUE( bsAll.all() );
    SW_EXPECT_EQUAL( 8u, bsAll.count() );

    bsAll.reset();
    SW_EXPECT_TRUE( bsAll.none() );
    SW_EXPECT_EQUAL( 0u, bsAll.count() );

    bsAll.flip();
    SW_EXPECT_TRUE( bsAll.all() );

    SW_EXPECT_EQUAL( sw::string( "1100" ), bsEqual1.to_string() );
}

/**
 * @brief [DataStructureTest] 단일 생산자 · 단일 소비자 ConcurrentQueue 기본과 동시성
 */
SW_TEST_CASE( DataStructureTest, ConcurrentQueueSingleProducerBasicAndConcurrent )
{
    sw::ConcurrentQueue<int32, 64, sw::QueueMode::SingleProducerSingleConsumer> queue;
    SW_EXPECT_TRUE( queue.empty() );
    SW_EXPECT_EQUAL( 0u, queue.size() );

    bool bPush1 = queue.enqueue( 100 );
    bool bPush2 = queue.enqueue( 200 );
    SW_EXPECT_TRUE( bPush1 );
    SW_EXPECT_TRUE( bPush2 );
    SW_EXPECT_EQUAL( 2u, queue.size() );

    int32 value1{ 0 };
    int32 value2{ 0 };
    bool  bPop1 = queue.dequeue( value1 );
    bool  bPop2 = queue.dequeue( value2 );
    SW_EXPECT_TRUE( bPop1 );
    SW_EXPECT_TRUE( bPop2 );
    SW_EXPECT_EQUAL( 100, value1 );
    SW_EXPECT_EQUAL( 200, value2 );
    SW_EXPECT_TRUE( queue.empty() );

    sw::thread producer( ThreadTestAccess::getKey(), "TestWorker", [&queue]()
    {
        for ( int32 itemIndex = 0; itemIndex < 1000; ++itemIndex )
        {
            while ( queue.enqueue( itemIndex ) == false )
            {
                ThreadUtil::yield();
            }
        }
    } );

    sw::thread consumer( ThreadTestAccess::getKey(), "TestWorker", [&queue]()
    {
        int32 receivedCount{ 0 };
        while ( receivedCount < 1000 )
        {
            int32 element{ 0 };
            if ( queue.dequeue( element ) )
                receivedCount++;
            else
                ThreadUtil::yield();
        }
    } );

    producer.join();
    consumer.join();

    SW_EXPECT_TRUE( queue.empty() );
}

/**
 * @brief [DataStructureTest] ConcurrentQueue 의 복사 enqueue 와 이동 tryEnqueue 가 같은 슬롯 예약을 쓴다 — 가득 차면 둘 다 false 이고 거절한 값은 그대로, 순서는 FIFO
 */
SW_TEST_CASE( DataStructureTest, ConcurrentQueueBothEnqueueOverloadsStopWhenFull )
{
    sw::ConcurrentQueue<sw::string, 4> queue;
    const sw::string                   first{ "first" };
    SW_EXPECT_TRUE( queue.enqueue( first ) );
    sw::string second{ "second" };
    SW_EXPECT_TRUE( queue.tryEnqueue( second ) );
    SW_EXPECT_TRUE( queue.enqueue( first ) );
    sw::string fourth{ "fourth" };
    SW_EXPECT_TRUE( queue.tryEnqueue( fourth ) );

    const sw::string overflow{ "overflow" };
    SW_EXPECT_FALSE( queue.enqueue( overflow ) );
    // 가득 찬 큐가 거절한 값은 옮겨지지 않는다 — 부르는 쪽이 그대로 다시 쓴다.
    sw::string rejected{ "a rejected item long enough to live outside the small buffer" };
    SW_EXPECT_FALSE( queue.tryEnqueue( rejected ) );
    SW_EXPECT_EQUAL( sw::string( "a rejected item long enough to live outside the small buffer" ), rejected );
    SW_EXPECT_EQUAL( 4u, queue.size() );

    sw::string item;
    SW_EXPECT_TRUE( queue.dequeue( item ) );
    SW_EXPECT_EQUAL( sw::string( "first" ), item );
    sw::string fifth{ "fifth" };
    SW_EXPECT_TRUE( queue.tryEnqueue( fifth ) );

    sw::vector<sw::string> listItem;
    SW_EXPECT_EQUAL( 4u, queue.takeAll( listItem ) );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listItem.size() ) );
    SW_EXPECT_EQUAL( sw::string( "second" ), listItem[0] );
    SW_EXPECT_EQUAL( sw::string( "first" ), listItem[1] );
    SW_EXPECT_EQUAL( sw::string( "fourth" ), listItem[2] );
    SW_EXPECT_EQUAL( sw::string( "fifth" ), listItem[3] );
    SW_EXPECT_TRUE( queue.empty() );
}

/**
 * @brief [DataStructureTest] ConcurrentQueue 멀티스레드
 */
SW_TEST_CASE( DataStructureTest, ConcurrentQueueMultiThread )
{
    sw::ConcurrentQueue<int32, 128> queue;
    SW_EXPECT_TRUE( queue.empty() );
    SW_EXPECT_EQUAL( 0u, queue.size() );

    constexpr int32   kItemsPerThread = 500;
    constexpr int32   kProducerCount   = 4;
    constexpr int32   kConsumerCount   = 4;
    sw::atomic<int32> totalSumReceived{ 0 };

    sw::vector<sw::thread> listProducer;
    for ( int32 producerIndex = 0; producerIndex < kProducerCount; ++producerIndex )
    {
        listProducer.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&queue, producerIndex]()
        {
            for ( int32 itemIndex = 0; itemIndex < kItemsPerThread; ++itemIndex )
            {
                while ( queue.enqueue( producerIndex * 10000 + itemIndex ) == false )
                {
                    ThreadUtil::yield();
                }
            }
        } );
    }

    sw::vector<sw::thread> listConsumer;
    for ( int32 consumerIndex = 0; consumerIndex < kConsumerCount; ++consumerIndex )
    {
        listConsumer.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&queue, &totalSumReceived]()
        {
            int32 count{ 0 };
            int32 target = ( kProducerCount * kItemsPerThread ) / kConsumerCount;
            while ( count < target )
            {
                int32 item{ 0 };
                if ( queue.dequeue( item ) )
                {
                    totalSumReceived.fetch_add( 1, std::memory_order_relaxed );
                    count++;
                }
                else
                {
                    ThreadUtil::yield();
                }
            }
        } );
    }

    for ( sw::thread& t : listProducer )
    {
        t.join();
    }
    for ( sw::thread& t : listConsumer )
    {
        t.join();
    }

    SW_EXPECT_TRUE( queue.empty() );
    SW_EXPECT_EQUAL( kProducerCount * kItemsPerThread, totalSumReceived.load() );
}

/**
 * @brief [DataStructureTest] sw::array 생성, 접근, 채우기 및 이터레이터 검증
 */
SW_TEST_CASE( DataStructureTest, ArrayOperations )
{
    // 1) 초기화 리스트 생성
    sw::array<int32, 4> arrValue{ 10, 20, 30, 40 };
    SW_EXPECT_EQUAL( 4u, arrValue.size() );
    SW_EXPECT_FALSE( arrValue.empty() );
    SW_EXPECT_EQUAL( 10, arrValue.front() );
    SW_EXPECT_EQUAL( 40, arrValue.back() );
    SW_EXPECT_EQUAL( 20, arrValue[1] );
    SW_EXPECT_EQUAL( 30, arrValue.at( 2 ) );

    // 2) 이터레이터 및 범위 기반 for
    int32 sum{ 0 };
    for ( const int32 element : arrValue )
    {
        sum += element;
    }
    SW_EXPECT_EQUAL( 100, sum );

    // 3) fill
    arrValue.fill( 99 );
    SW_EXPECT_EQUAL( 99, arrValue[0] );
    SW_EXPECT_EQUAL( 99, arrValue[1] );
    SW_EXPECT_EQUAL( 99, arrValue[2] );
    SW_EXPECT_EQUAL( 99, arrValue[3] );

    // 4) 복사 및 비교 연산
    sw::array<int32, 4> arrCopyArr = arrValue;
    SW_EXPECT_TRUE( arrCopyArr == arrValue );
    arrCopyArr[0] = 100;
    SW_EXPECT_TRUE( arrCopyArr != arrValue );
    SW_EXPECT_TRUE( arrValue < arrCopyArr );
}

/**
 * @brief [DataStructureTest] sw::map 및 sw::set 정렬 컨테이너 연산 검증
 */
SW_TEST_CASE( DataStructureTest, MapAndSetOperations )
{
    // 1) sw::map
    sw::map<sw::string, int32> mapA;
    mapA["Bravo"]   = 20;
    mapA["Alpha"]   = 10;
    mapA["Charlie"] = 30;

    SW_EXPECT_EQUAL( 3u, mapA.size() );
    SW_EXPECT_TRUE( ContainerUtil::contains( mapA, "Alpha" ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( mapA, "Bravo" ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( mapA, "Delta" ) );

    auto itBravo = mapA.find( "Bravo" );
    SW_EXPECT_TRUE( itBravo != mapA.end() );
    if ( itBravo != mapA.end() )
        SW_EXPECT_EQUAL( 20, itBravo->second );

    mapA.erase( "Alpha" );
    SW_EXPECT_EQUAL( 2u, mapA.size() );
    SW_EXPECT_FALSE( ContainerUtil::contains( mapA, "Alpha" ) );

    // 2) sw::set
    sw::set<int32> uniqueA;
    uniqueA.insert( 30 );
    uniqueA.insert( 10 );
    uniqueA.insert( 20 );
    uniqueA.insert( 10 ); // 중복 무시

    SW_EXPECT_EQUAL( 3u, uniqueA.size() );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueA, 10 ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueA, 20 ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueA, 30 ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( uniqueA, 40 ) );

    // 정렬 순회 검증
    sw::vector<int32> listSorted;
    for ( const int32 element : uniqueA )
    {
        listSorted.push_back( element );
    }
    SW_EXPECT_EQUAL( 3u, listSorted.size() );
    SW_EXPECT_EQUAL( 10, listSorted[0] );
    SW_EXPECT_EQUAL( 20, listSorted[1] );
    SW_EXPECT_EQUAL( 30, listSorted[2] );

    uniqueA.erase( 20 );
    SW_EXPECT_EQUAL( 2u, uniqueA.size() );
    SW_EXPECT_FALSE( ContainerUtil::contains( uniqueA, 20 ) );

    // 조건으로 지우면 맞는 원소만 빠지고 지운 수를 돌려준다
    SW_EXPECT_EQUAL( 1u, ContainerUtil::removeIf( uniqueA, []( int32 value )
    { return value == 30; } ) );
    SW_EXPECT_EQUAL( 1u, uniqueA.size() );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueA, 10 ) );
    SW_EXPECT_EQUAL( 2u, ContainerUtil::removeIf( mapA, []( const auto& entry )
    { return entry.second >= 20; } ) );
    SW_EXPECT_TRUE( mapA.empty() );
}

#if !defined( SW_ENABLE_STL_CONTAINER ) // std 구성은 std::map 그대로라 겹침을 보지 않는다
/**
 * @brief [DataStructureTest] 같은 키가 두 줄인 sw::map 초기화 리스트는 단언하고 먼저 온 줄을 남긴다(생성 · 대입 둘 다)
 * @details 고정 표(키 번호 · 상태 코드)를 초기화 리스트로 적는다. 겹친 뒷줄을 조용히 버리면 표의 오타가 런타임에 값 하나가 사라진 것으로만 보인다.
 */
SW_TEST_CASE( DataStructureTest, MapInitializerListWithDuplicateKeyAsserts )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    test::ScopedAssertCapture assertCapture;

    const sw::map<uint32, int32> mapCode{
        {200, 1},
        {404, 2},
        {200, 3},
    };
    SW_EXPECT_EQUAL( 2u, mapCode.size() );
    SW_EXPECT_EQUAL( 1, mapCode.at( 200u ) );

    sw::map<uint32, int32> mapAssigned;
    mapAssigned = {
        {7, 1},
        {7, 2},
    };
    SW_EXPECT_EQUAL( 1u, mapAssigned.size() );

    const sw::map<uint32, int32> mapUnique{
        {1, 1},
        {2, 2},
    };
    SW_EXPECT_EQUAL( 2u, mapUnique.size() );

    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
}
#endif

/**
 * @brief [DataStructureTest] sw::unordered_map 및 sw::unordered_set 해시 컨테이너 연산 검증
 */
SW_TEST_CASE( DataStructureTest, UnorderedMapAndSetOperations )
{
    // 1) sw::unordered_map
    sw::unordered_map<int32, sw::string> mapUMap;
    mapUMap[100] = "OneHundred";
    mapUMap[200] = "TwoHundred";
    mapUMap[300] = "ThreeHundred";

    SW_EXPECT_EQUAL( 3u, mapUMap.size() );
    SW_EXPECT_TRUE( ContainerUtil::contains( mapUMap, 100 ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( mapUMap, 200 ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( mapUMap, 400 ) );

    auto it = mapUMap.find( 100 );
    SW_EXPECT_TRUE( it != mapUMap.end() );
    if ( it != mapUMap.end() )
        SW_EXPECT_EQUAL( sw::string( "OneHundred" ), it->second );

    mapUMap.erase( 100 );
    SW_EXPECT_EQUAL( 2u, mapUMap.size() );
    SW_EXPECT_FALSE( ContainerUtil::contains( mapUMap, 100 ) );

    // 2) sw::unordered_set
    sw::unordered_set<int32> uniqueUSet;
    uniqueUSet.insert( 42 );
    uniqueUSet.insert( 84 );
    uniqueUSet.insert( 42 ); // 중복 무시

    SW_EXPECT_EQUAL( 2u, uniqueUSet.size() );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueUSet, 42 ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueUSet, 84 ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( uniqueUSet, 99 ) );
    SW_EXPECT_EQUAL( 1u, uniqueUSet.count( 42 ) );
    SW_EXPECT_EQUAL( 0u, uniqueUSet.count( 99 ) );

    uniqueUSet.erase( 42 );
    SW_EXPECT_EQUAL( 1u, uniqueUSet.size() );
    SW_EXPECT_FALSE( ContainerUtil::contains( uniqueUSet, 42 ) );
}

/**
 * @brief [DataStructureTest] sw::deque 양방향 컨테이너 연산 검증
 */
SW_TEST_CASE( DataStructureTest, DequeOperations )
{
    sw::deque<int32> listDq;
    listDq.push_back( 20 );
    listDq.push_front( 10 );
    listDq.push_back( 30 );

    SW_EXPECT_EQUAL( 3u, listDq.size() );
    SW_EXPECT_EQUAL( 10, listDq.front() );
    SW_EXPECT_EQUAL( 30, listDq.back() );
    SW_EXPECT_EQUAL( 20, listDq[1] );

    listDq.pop_front();
    SW_EXPECT_EQUAL( 2u, listDq.size() );
    SW_EXPECT_EQUAL( 20, listDq.front() );

    listDq.pop_back();
    SW_EXPECT_EQUAL( 1u, listDq.size() );
    SW_EXPECT_EQUAL( 20, listDq.front() );
}

/**
 * @brief [DataStructureTest] SpinLock 기본 lock/unlock, try_lock, isLocked 및 멀티스레드 상호 배제 검증
 */
SW_TEST_CASE( DataStructureTest, SpinLockMutualExclusion )
{
    sw::SpinLock spinLock;
    SW_EXPECT_FALSE( spinLock.isLocked() );

    // 1) try_lock 및 unlock
    expectSpinLockTryLock( spinLock );

    // 2) lock & ScopedLock 연동
    {
        ScopedLock<SpinLock> lock{ spinLock };
        SW_EXPECT_TRUE( spinLock.isLocked() );
    }
    SW_EXPECT_FALSE( spinLock.isLocked() );

    // 3) 멀티스레드 동시 증가 상호 배제 검증
    constexpr int32 kThreadCount  = 4;
    constexpr int32 kIterations   = 1000;
    int32           sharedCounter = 0;

    sw::vector<sw::thread> listWorker;
    listWorker.reserve( kThreadCount );

    for ( int32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        listWorker.emplace_back( ThreadTestAccess::getKey(), "TestWorker",
                                  [&]()
        {
            for ( int32 iterIndex = 0; iterIndex < kIterations; ++iterIndex )
            {
                ScopedLock<SpinLock> lock{ spinLock };
                sharedCounter++;
            }
        } );
    }

    for ( sw::thread& worker : listWorker )
    {
        worker.join();
    }

    SW_EXPECT_EQUAL( kThreadCount * kIterations, sharedCounter );
}

/**
 * @brief [DataStructureTest] WorkStealingDeque LIFO push/pop 및 FIFO steal 동작 검증
 */
SW_TEST_CASE( DataStructureTest, WorkStealingDequePushPopSteal )
{
    sw::WorkStealingDeque<int32> deque( 16 );

    // 빈 덱에서 pop / steal 실패 검증
    int32 outValue = 0;
    SW_EXPECT_FALSE( deque.pop( outValue ) );
    SW_EXPECT_FALSE( deque.steal( outValue ) );

    // 1) 소유자 LIFO push & pop
    SW_EXPECT_TRUE( deque.push( 100 ) );
    SW_EXPECT_TRUE( deque.push( 200 ) );
    SW_EXPECT_TRUE( deque.push( 300 ) );

    // LIFO pop -> 300
    SW_EXPECT_TRUE( deque.pop( outValue ) );
    SW_EXPECT_EQUAL( 300, outValue );

    // 2) 타 스레드 FIFO steal -> 100
    SW_EXPECT_TRUE( deque.steal( outValue ) );
    SW_EXPECT_EQUAL( 100, outValue );

    // 마지막 남은 원소 -> 200
    SW_EXPECT_TRUE( deque.pop( outValue ) );
    SW_EXPECT_EQUAL( 200, outValue );

    // 다시 빈 상태
    SW_EXPECT_FALSE( deque.pop( outValue ) );
    SW_EXPECT_FALSE( deque.steal( outValue ) );
}

/**
 * @brief [DataStructureTest] WorkStealingDeque 멀티스레드 동시 Push/Pop 및 다중 Steal 무결성 스트레스 검증
 */
SW_TEST_CASE( DataStructureTest, WorkStealingDequeMultiThreadStress )
{
    constexpr int32              kTotalItems = 1000;
    constexpr int32              kStealCount = 3;
    sw::WorkStealingDeque<int32> deque( 2048 );

    sw::atomic<bool>  bProducerDone{ false };
    sw::atomic<int64> totalSumPopped{ 0 };
    sw::atomic<int32> totalCountPopped{ 0 };
    sw::atomic<int64> totalSumStolen{ 0 };
    sw::atomic<int32> totalCountStolen{ 0 };

    // 1) 3개 Stealer 스레드
    sw::vector<sw::thread> listStealer;
    listStealer.reserve( kStealCount );
    for ( int32 stealerIndex = 0; stealerIndex < kStealCount; ++stealerIndex )
    {
        listStealer.emplace_back( ThreadTestAccess::getKey(), "TestWorker",
                                   [&]()
        {
            int32 item = 0;
            while ( bProducerDone.load( std::memory_order_acquire ) == false || deque.steal( item ) )
            {
                if ( deque.steal( item ) )
                {
                    totalSumStolen.fetch_add( item, std::memory_order_relaxed );
                    totalCountStolen.fetch_add( 1, std::memory_order_relaxed );
                }
                else
                {
                    ThreadUtil::yield();
                }
            }
        } );
    }

    // 2) Producer (Owner) 스레드: push 하면서 간헐적 pop
    int64 expectedSum = 0;
    for ( int32 index = 1; index <= kTotalItems; ++index )
    {
        expectedSum += index;
        deque.push( index );
        if ( ( index % 3 ) == 0 )
        {
            int32 popped = 0;
            if ( deque.pop( popped ) )
            {
                totalSumPopped.fetch_add( popped, std::memory_order_relaxed );
                totalCountPopped.fetch_add( 1, std::memory_order_relaxed );
            }
        }
    }

    // 남은 항목 owner가 pop
    int32 remaining = 0;
    while ( deque.pop( remaining ) )
    {
        totalSumPopped.fetch_add( remaining, std::memory_order_relaxed );
        totalCountPopped.fetch_add( 1, std::memory_order_relaxed );
    }

    bProducerDone.store( true, std::memory_order_release );

    for ( sw::thread& stealer : listStealer )
    {
        stealer.join();
    }

    // 최종 합산 및 개수 일치 검증 (유실 또는 중복 0건)
    const int32 totalProcessedCount = totalCountPopped.load() + totalCountStolen.load();
    const int64 totalProcessedSum   = totalSumPopped.load() + totalSumStolen.load();

    SW_EXPECT_EQUAL( kTotalItems, totalProcessedCount );
    SW_EXPECT_EQUAL( expectedSum, totalProcessedSum );
}

/**
 * @brief [DataStructureTest] pair 기본 및 구조화 바인딩
 */
SW_TEST_CASE( DataStructureTest, PairBasicAndStructuredBinding )
{
    sw::pair<int32, sw::string> p1{ 42, "hello" };
    SW_EXPECT_EQUAL( 42, p1.first );
    SW_EXPECT_EQUAL( sw::string( "hello" ), p1.second );

    const auto [num, str] = p1;
    SW_EXPECT_EQUAL( 42, num );
    SW_EXPECT_EQUAL( sw::string( "hello" ), str );

    auto p2 = sw::make_pair( 100, 200 );
    SW_EXPECT_EQUAL( 100, p2.first );
    SW_EXPECT_EQUAL( 200, p2.second );
}

/**
 * @brief [DataStructureTest] pair 는 빈 형식이 들어가도 늘 데이터 멤버 first · second 를 두고(구조적 바인딩 포함) 빈 형식은 0 바이트로 담는다. 빈 형식이 없는 쌍의 배치는 그대로다
 */
SW_TEST_CASE( DataStructureTest, PairKeepsMembersAndPacksEmpty )
{
    static_assert( sizeof( sw::pair<int32, int32> ) == 8, "pair<int, int> must be 8 bytes" );
    // 생성자가 있고 꼬리 패딩이 있는 첫 칸 — 속성이 붙으면 Itanium ABI 가 둘째 칸을 패딩에 넣어 16 바이트가 된다
    static_assert( sizeof( sw::pair<PairPaddedTestValue, uint8> ) == 3 * sizeof( int64 ), "non-empty pair must not reuse tail padding" );

    sw::pair<EmptyTestHasher, int32> pEmptyFirst{ EmptyTestHasher{}, 1234 };
    SW_EXPECT_EQUAL( 1234, pEmptyFirst.second );
    SW_EXPECT_EQUAL( static_cast<size_t>( 10 * 2654435761u ), pEmptyFirst.first( 10 ) ); // first 는 함수 객체 멤버다

    const auto& [hasher, value] = pEmptyFirst;
    SW_EXPECT_EQUAL( 1234, value );
    SW_EXPECT_EQUAL( static_cast<size_t>( 10 * 2654435761u ), hasher( 10 ) );

#if !defined( SW_ENABLE_STL_CONTAINER ) // std 구성은 std::pair 그대로라 압축하지 않는다
    static_assert( sizeof( sw::pair<EmptyTestHasher, int32*> ) == sizeof( int32* ), "Empty + pointer must be pointer size" );
    static_assert( sizeof( sw::pair<int32*, EmptyTestHasher> ) == sizeof( int32* ), "pointer + Empty must be pointer size" );
    static_assert( sizeof( sw::pair<EmptyTestHasher, EmptyTestEqual> ) == 1, "Empty + Empty must be 1 byte" );
    static_assert( sizeof( sw::pair<EmptyTestHasher, EmptyTestHasher> ) == 2, "same Empty twice needs two addresses" );
#endif
    sw::pair<EmptyTestHasher, EmptyTestEqual> both{};
    SW_EXPECT_TRUE( both.second( 5, 5 ) );
    SW_EXPECT_FALSE( both.second( 10, 20 ) );

    // 조각 생성(map::try_emplace 가 가는 길)은 std::pair 와 같이 괄호 초기화다 — 중괄호면 { 3, 7 } 두 원소가 된다
    const sw::pair<int32, sw::vector<int32>> built{ std::piecewise_construct, std::forward_as_tuple( 1 ), std::forward_as_tuple( size_t{ 3 }, 7 ) };
    SW_EXPECT_EQUAL( size_t{ 3 }, built.second.size() );
}

/**
 * @brief [DataStructureTest] 단일 생산자 · 단일 소비자 ConcurrentQueue 고속 대량 처리 및 순서 보장 스트레스 테스트 (10만 건)
 */
SW_TEST_CASE( DataStructureTest, ConcurrentQueueSingleProducerStress )
{
    constexpr int32                                                               kTotalItems = 100000;
    sw::ConcurrentQueue<int32, 2048, sw::QueueMode::SingleProducerSingleConsumer> queue;

    sw::atomic<bool>  bProducerDone{ false };
    sw::atomic<int64> sumConsumed{ 0 };
    sw::atomic<int32> countConsumed{ 0 };
    bool              bOrderPreserved = true;

    // Consumer 스레드
    sw::thread consumer( ThreadTestAccess::getKey(), "TestWorker", [&queue, &bProducerDone, &sumConsumed, &countConsumed, &bOrderPreserved]()
    {
        int32 expectedNext = 1;
        int32 item         = 0;
        while ( bProducerDone.load( std::memory_order_acquire ) == false || queue.empty() == false )
        {
            if ( queue.dequeue( item ) )
            {
                if ( item != expectedNext )
                    bOrderPreserved = false;
                ++expectedNext;
                sumConsumed.fetch_add( item, std::memory_order_relaxed );
                countConsumed.fetch_add( 1, std::memory_order_relaxed );
            }
            else
            {
                ThreadUtil::yield();
            }
        }
    } );

    // Producer 스레드
    int64 expectedSum = 0;
    for ( int32 index = 1; index <= kTotalItems; ++index )
    {
        expectedSum += index;
        while ( queue.enqueue( index ) == false )
        {
            ThreadUtil::yield();
        }
    }
    bProducerDone.store( true, std::memory_order_release );

    consumer.join();

    SW_EXPECT_TRUE( bOrderPreserved );
    SW_EXPECT_EQUAL( kTotalItems, countConsumed.load() );
    SW_EXPECT_EQUAL( expectedSum, sumConsumed.load() );
}

/**
 * @brief [DataStructureTest] ConcurrentQueue 다중 생산자·다중 소비자(MPMC) 동시성 스트레스 테스트 (10만 건)
 */
SW_TEST_CASE( DataStructureTest, ConcurrentQueueMPMCStress )
{
    constexpr int32 kProducers        = 4;
    constexpr int32 kConsumers        = 4;
    constexpr int32 kItemsPerProducer = 25000;
    constexpr int32 kTotalItems       = kProducers * kItemsPerProducer;

    sw::ConcurrentQueue<int32, 4096> queue;
    sw::atomic<int32>                activeProducers{ kProducers };
    sw::atomic<int64>                sumConsumed{ 0 };
    sw::atomic<int32>                countConsumed{ 0 };

    sw::vector<sw::thread> listConsumer;
    listConsumer.reserve( kConsumers );
    for ( int32 consumerIndex = 0; consumerIndex < kConsumers; ++consumerIndex )
    {
        listConsumer.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&queue, &activeProducers, &sumConsumed, &countConsumed]()
        {
            int32 item = 0;
            while ( activeProducers.load( std::memory_order_acquire ) > 0 || queue.empty() == false )
            {
                if ( queue.dequeue( item ) )
                {
                    sumConsumed.fetch_add( item, std::memory_order_relaxed );
                    countConsumed.fetch_add( 1, std::memory_order_relaxed );
                }
                else
                {
                    ThreadUtil::yield();
                }
            }
        } );
    }

    sw::vector<sw::thread> listProducer;
    listProducer.reserve( kProducers );
    int64 expectedSum = 0;

    for ( int32 producerIndex = 0; producerIndex < kProducers; ++producerIndex )
    {
        const int32 baseValue = producerIndex * kItemsPerProducer;
        for ( int32 index = 1; index <= kItemsPerProducer; ++index )
        {
            expectedSum += ( baseValue + index );
        }

        listProducer.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&queue, &activeProducers, baseValue]()
        {
            for ( int32 index = 1; index <= kItemsPerProducer; ++index )
            {
                while ( queue.enqueue( baseValue + index ) == false )
                {
                    ThreadUtil::yield();
                }
            }
            activeProducers.fetch_sub( 1, std::memory_order_release );
        } );
    }

    for ( sw::thread& producer : listProducer )
    {
        producer.join();
    }

    for ( sw::thread& consumer : listConsumer )
    {
        consumer.join();
    }

    SW_EXPECT_EQUAL( kTotalItems, countConsumed.load() );
    SW_EXPECT_EQUAL( expectedSum, sumConsumed.load() );
}

/**
 * @brief [DataStructureTest] 실행 때 용량 ConcurrentQueue 는 받은 개수를 2 의 거듭제곱으로 올리고, 가득 차면 컴파일 상수 판과 같이 false 다
 * @details 원소는 소멸자가 있는 문자열이다 — 버퍼를 풀 때 남은 원소의 소멸자가 불려야 한다(ASan 이 새는 것을 본다).
 */
SW_TEST_CASE( DataStructureTest, RuntimeCapacityConcurrentQueueRoundsUpAndStopsWhenFull )
{
    sw::ConcurrentQueue<sw::string, sw::kRuntimeQueueCapacity> queue{ 3 };
    SW_REQUIRE_EQUAL( 4u, queue.capacity() );
    const sw::string longItem{ "a long string that does not fit the small buffer" };
    for ( uint32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( queue.enqueue( longItem ) );
    }
    sw::string overflow{ "overflow" };
    SW_EXPECT_FALSE( queue.tryEnqueue( overflow ) );
    SW_EXPECT_EQUAL( 4u, queue.size() );

    sw::string item;
    SW_EXPECT_TRUE( queue.dequeue( item ) );
    sw::string afterWrap{ "after wrap" };
    SW_EXPECT_TRUE( queue.tryEnqueue( afterWrap ) );
    SW_EXPECT_EQUAL( 4u, queue.size() );

    const sw::ConcurrentQueue<int32, sw::kRuntimeQueueCapacity> tiny{ 0 };
    SW_EXPECT_EQUAL( 2u, tiny.capacity() ); // 최소 2 — 칸 하나면 시퀀스 번호가 "빔" 과 "참" 을 가르지 못한다
    const sw::ConcurrentQueue<int32, sw::kRuntimeQueueCapacity> exact{ 1024 };
    SW_EXPECT_EQUAL( 1024u, exact.capacity() );
}

/**
 * @brief [DataStructureTest] 실행 때 용량 ConcurrentQueue 의 MPMC 스트레스(생산 4 · 소비 4, 10만 건) — 컴파일 상수 판과 같은 알고리즘이 버퍼 위치만 달리해 돈다
 */
SW_TEST_CASE( DataStructureTest, RuntimeCapacityConcurrentQueueMPMCStress )
{
    constexpr int32 kProducers        = 4;
    constexpr int32 kConsumers        = 4;
    constexpr int32 kItemsPerProducer = 25000;
    constexpr int32 kTotalItems       = kProducers * kItemsPerProducer;

    sw::ConcurrentQueue<int32, sw::kRuntimeQueueCapacity> queue{ 1000 };
    SW_REQUIRE_EQUAL( 1024u, queue.capacity() );
    sw::atomic<int32> activeProducers{ kProducers };
    sw::atomic<int64> sumConsumed{ 0 };
    sw::atomic<int32> countConsumed{ 0 };

    sw::vector<sw::thread> listConsumer;
    listConsumer.reserve( kConsumers );
    for ( int32 consumerIndex = 0; consumerIndex < kConsumers; ++consumerIndex )
    {
        listConsumer.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&queue, &activeProducers, &sumConsumed, &countConsumed]()
        {
            int32 item = 0;
            while ( activeProducers.load( std::memory_order_acquire ) > 0 || queue.empty() == false )
            {
                if ( queue.dequeue( item ) )
                {
                    sumConsumed.fetch_add( item, std::memory_order_relaxed );
                    countConsumed.fetch_add( 1, std::memory_order_relaxed );
                }
                else
                {
                    ThreadUtil::yield();
                }
            }
        } );
    }

    sw::vector<sw::thread> listProducer;
    listProducer.reserve( kProducers );
    int64 expectedSum = 0;
    for ( int32 producerIndex = 0; producerIndex < kProducers; ++producerIndex )
    {
        const int32 baseValue = producerIndex * kItemsPerProducer;
        for ( int32 index = 1; index <= kItemsPerProducer; ++index )
        {
            expectedSum += ( baseValue + index );
        }
        listProducer.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&queue, &activeProducers, baseValue]()
        {
            for ( int32 index = 1; index <= kItemsPerProducer; ++index )
            {
                while ( queue.enqueue( baseValue + index ) == false )
                {
                    ThreadUtil::yield();
                }
            }
            activeProducers.fetch_sub( 1, std::memory_order_release );
        } );
    }
    for ( sw::thread& producer : listProducer )
    {
        producer.join();
    }
    for ( sw::thread& consumer : listConsumer )
    {
        consumer.join();
    }
    SW_EXPECT_EQUAL( kTotalItems, countConsumed.load() );
    SW_EXPECT_EQUAL( expectedSum, sumConsumed.load() );
}

/**
 * @brief [DataStructureTest] DynamicBitset::parse 는 '0' · '1' 이 아닌 글자가 있으면 실패하고 값을 바꾸지 않는다
 * @details 예전 문자열 생성자는 잘못된 글자를 로그만 남기고 0 으로 읽었다(폴백). 맨 왼쪽 글자가 가장 높은 비트다.
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetParseRejectsInvalidCharacters )
{
    sw::DynamicBitset bitset = parseBits( "11" );
    SW_EXPECT_FALSE( sw::DynamicBitset::parse( "10A1B0", bitset ) );
    SW_EXPECT_FALSE( sw::DynamicBitset::parse( " 1", bitset ) );
    SW_EXPECT_TRUE( bitset == parseBits( "11" ) );

    SW_REQUIRE_TRUE( sw::DynamicBitset::parse( "100100", bitset ) );
    SW_EXPECT_EQUAL( 6u, bitset.size() );
    SW_EXPECT_TRUE( bitset.test( 5 ) );
    SW_EXPECT_TRUE( bitset.test( 2 ) );
    SW_EXPECT_FALSE( bitset.test( 0 ) );

    SW_REQUIRE_TRUE( sw::DynamicBitset::parse( "", bitset ) );
    SW_EXPECT_TRUE( bitset.empty() );

    // 블록 경계(64 · 65 비트): to_string 과 왕복하고 남는 비트는 0 이다
    for ( const uint32 bitCount : { 63u, 64u, 65u, 128u } )
    {
        sw::string text( bitCount, '1' );
        text[0] = '0';
        SW_REQUIRE_TRUE( sw::DynamicBitset::parse( text, bitset ) );
        SW_EXPECT_EQUAL( bitCount, bitset.size() );
        SW_EXPECT_EQUAL( bitCount - 1, bitset.count() );
        SW_EXPECT_EQUAL( text, bitset.to_string() );
    }
}

/**
 * @brief [DataStructureTest] DynamicBitset::push_back 과 resize( n, true ) 는 블록 경계를 넘어도 마지막 블록의 남는 비트를 0 으로 둔다
 * @details 남는 비트가 켜지면 count · == · any 가 틀린다. 0 비트 · 64 배수 · 경계 하나 넘김을 본다.
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetGrowKeepsTailBitsClear )
{
    sw::DynamicBitset pushed;
    sw::DynamicBitset reference( 130 );
    for ( uint32 bitIndex = 0; bitIndex < 130; ++bitIndex )
    {
        const bool bValue = ( bitIndex % 3 ) == 0;
        pushed.push_back( bValue );
        reference.set( bitIndex, bValue );
    }
    SW_EXPECT_EQUAL( 130u, pushed.size() );
    SW_EXPECT_TRUE( pushed == reference );
    SW_EXPECT_EQUAL( reference.count(), pushed.count() );

    // 남는 비트가 0 이어야 ~ 뒤의 개수가 맞다
    SW_EXPECT_EQUAL( 130u - reference.count(), ( ~pushed ).count() );

    for ( const uint32 startSize : { 0u, 1u, 63u, 64u, 65u } )
    {
        sw::DynamicBitset grown( startSize );
        grown.resize( startSize + 70, true );
        SW_EXPECT_EQUAL( startSize + 70, grown.size() );
        SW_EXPECT_EQUAL( 70u, grown.count() );
        SW_EXPECT_TRUE( startSize == 0u || grown.test( startSize - 1 ) == false );
        SW_EXPECT_TRUE( grown.test( startSize ) );

        // 줄였다가 0 으로 다시 늘리면 지운 자리는 0 이다
        grown.resize( startSize + 1 );
        grown.resize( startSize + 70, false );
        SW_EXPECT_EQUAL( 1u, grown.count() );
    }
}

/**
 * @brief [DataStructureTest] DynamicBitset 의 블록 단위 연산이 비트 하나씩 계산한 모델과 같은 답을 낸다(무작위 입력)
 * @details 블록 루프(&= · |= · ^= · ~ · << · >> · == · < · to_string · parse)는 블록 경계와 마지막 블록의 남는 비트에서 틀리기 쉽다.
 *          크기 0 · 1 · 63 · 64 · 65 · 128 · 129 · 1000 과 시프트 양 0 · 1 · 63 · 64 · 65 · n-1 · n · n+5 를 비트 하나씩 계산한 값과 비교한다.
 */
SW_TEST_CASE( DataStructureTest, DynamicBitsetBlockOperationsMatchBitModel )
{
    uint64 seed = 0x5eed;
    for ( const uint32 bitCount : { 0u, 1u, 8u, 63u, 64u, 65u, 127u, 128u, 129u, 1000u } )
    {
        for ( uint32 trial = 0; trial < 4; ++trial )
        {
            sw::vector<uint8> listA( bitCount, 0 );
            sw::vector<uint8> listB( bitCount, 0 );
            sw::DynamicBitset bitsetA( bitCount );
            sw::DynamicBitset bitsetB( bitCount );
            for ( uint32 bitIndex = 0; bitIndex < bitCount; ++bitIndex )
            {
                seed            = sw::RandomMix::mix64( seed + sw::RandomMix::kGoldenRatio64 );
                listA[bitIndex] = static_cast<uint8>( seed & 1 );
                listB[bitIndex] = static_cast<uint8>( ( seed >> 1 ) & 1 );
                bitsetA.set( bitIndex, listA[bitIndex] != 0 );
                bitsetB.set( bitIndex, listB[bitIndex] != 0 );
            }
            expectBitsetMatchesModel( bitsetA, listA, "set" );

            sw::vector<uint8> listAnd( bitCount, 0 );
            sw::vector<uint8> listOr( bitCount, 0 );
            sw::vector<uint8> listXor( bitCount, 0 );
            sw::vector<uint8> listNot( bitCount, 0 );
            for ( uint32 bitIndex = 0; bitIndex < bitCount; ++bitIndex )
            {
                listAnd[bitIndex] = static_cast<uint8>( listA[bitIndex] & listB[bitIndex] );
                listOr[bitIndex]  = static_cast<uint8>( listA[bitIndex] | listB[bitIndex] );
                listXor[bitIndex] = static_cast<uint8>( listA[bitIndex] ^ listB[bitIndex] );
                listNot[bitIndex] = static_cast<uint8>( listA[bitIndex] ^ 1 );
            }
            expectBitsetMatchesModel( bitsetA & bitsetB, listAnd, "&" );
            expectBitsetMatchesModel( bitsetA | bitsetB, listOr, "|" );
            expectBitsetMatchesModel( bitsetA ^ bitsetB, listXor, "^" );
            expectBitsetMatchesModel( ~bitsetA, listNot, "~" );

            for ( const uint32 shift : { 0u, 1u, 3u, 63u, 64u, 65u, bitCount == 0 ? 0u : bitCount - 1, bitCount, bitCount + 5 } )
            {
                sw::vector<uint8> listLeft( bitCount, 0 );
                sw::vector<uint8> listRight( bitCount, 0 );
                for ( uint32 bitIndex = 0; bitIndex < bitCount; ++bitIndex )
                {
                    listLeft[bitIndex]  = bitIndex >= shift ? listA[bitIndex - shift] : uint8{ 0 };
                    listRight[bitIndex] = static_cast<uint64>( bitIndex ) + shift < bitCount ? listA[bitIndex + shift] : uint8{ 0 };
                }
                expectBitsetMatchesModel( bitsetA << shift, listLeft, "<<" );
                expectBitsetMatchesModel( bitsetA >> shift, listRight, ">>" );
            }

            // == · < 는 맨 위 비트부터 처음 다른 비트로 정한다
            bool bModelLess = false;
            bool bModelSame = true;
            for ( uint32 bitIndex = bitCount; bitIndex > 0; --bitIndex )
            {
                if ( listA[bitIndex - 1] != listB[bitIndex - 1] )
                {
                    bModelLess = listA[bitIndex - 1] < listB[bitIndex - 1];
                    bModelSame = false;
                    break;
                }
            }
            SW_EXPECT_EQUAL( bModelSame, bitsetA == bitsetB );
            SW_EXPECT_EQUAL( bModelLess, bitsetA < bitsetB );
            SW_EXPECT_TRUE( bitsetA == sw::DynamicBitset( bitsetA ) );
            SW_EXPECT_FALSE( bitsetA < bitsetA );

            // parse 는 to_string 의 역이고, 잘못된 글자가 어느 블록에 있든 실패하며 값을 바꾸지 않는다
            const sw::string  text = modelBitsToString( listA );
            sw::DynamicBitset parsed;
            SW_REQUIRE_TRUE( sw::DynamicBitset::parse( text, parsed ) );
            expectBitsetMatchesModel( parsed, listA, "parse" );
            SW_EXPECT_TRUE( parsed == bitsetA );
            for ( const uint32 badIndex : { 0u, 63u, 64u, bitCount / 2, bitCount == 0 ? 0u : bitCount - 1 } )
            {
                if ( badIndex >= bitCount )
                    continue;
                for ( const utf8 badDigit : { '2', '/', 'a', ' ' } )
                {
                    sw::string badText = text;
                    badText[badIndex]  = badDigit;
                    SW_EXPECT_FALSE( sw::DynamicBitset::parse( badText, parsed ) );
                    SW_EXPECT_TRUE( parsed == bitsetA );
                }
            }
        }
    }
}

/**
 * @brief [DataStructureTest] 네 연관 컨테이너 모두 키를 만들지 않고 찾는다
 * @details 0-Alloc 이종 검색은 `unordered_map.h` 가 계약으로 적어 둔 것이다. 해시 컨테이너는 C++17 std 멤버에 없는 조회라 `ContainerUtil::find` 로 부른다.
 *          std 구성(`SW_ENABLE_STL_CONTAINER`)의 해시 컨테이너는 이때 키를 한 번 만든다. 정렬 컨테이너는 `std::less<>` 라 두 구성 모두 키를 만들지 않는다.
 *
 * @note 이 케이스는 컴파일되는 것 자체가 검사다. 이종 오버로드가 사라지면 빌드가 선다.
 */
SW_TEST_CASE( DataStructureTest, AssociativeContainersFindWithoutBuildingAKey )
{
    const sw::string      stored{ "engine/shaders/surface/gbuffer.hlsl" };
    const sw::string_view probe{ stored.data(), stored.size() };
    const sw::string_view missing{ "engine/shaders/none.hlsl" };

    sw::map<sw::string, int32> mapOrderedMap;
    mapOrderedMap[stored] = 7;
    SW_EXPECT_TRUE( ContainerUtil::contains( mapOrderedMap, probe ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( mapOrderedMap, missing ) );

    sw::set<sw::string> uniqueOrderedSet;
    uniqueOrderedSet.insert( stored );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueOrderedSet, probe ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( uniqueOrderedSet, missing ) );

    sw::unordered_map<sw::string, int32> mapHashMap;
    mapHashMap[stored] = 7;
    SW_EXPECT_TRUE( ContainerUtil::find( mapHashMap, probe ) != mapHashMap.end() );
    SW_EXPECT_TRUE( ContainerUtil::find( mapHashMap, missing ) == mapHashMap.end() );

    sw::unordered_set<sw::string> uniqueHashSet;
    uniqueHashSet.insert( stored );
    SW_EXPECT_TRUE( ContainerUtil::find( uniqueHashSet, probe ) != uniqueHashSet.end() );
    SW_EXPECT_TRUE( ContainerUtil::find( uniqueHashSet, missing ) == uniqueHashSet.end() );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueHashSet, probe ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( uniqueHashSet, missing ) );
}

/**
 * @brief [DataStructureTest] 충돌 체인의 어느 자리를 지워도 나머지가 전부 남는다
 * @details `sw::unordered_map` 은 밀집 배열 + 버킷 체인이고, `erase` 는 **마지막 원소를 지운
 *          자리로 옮긴다**(swap-and-pop). 그러면 "마지막 원소를 가리키던 체인 링크"를 새 자리로
 *          고쳐 줘야 하는데, 그 고치기가 어긋나면 지우지도 않은 키가 조회에서 사라진다.
 *          특히 까다로운 것이 지우려는 원소의 바로 앞 노드가 마지막 원소인 경우다 — 링크를
 *          끊는 것과 옮기는 것이 같은 노드를 건드린다.
 *
 *          해시를 전부 0 으로 만들어 한 버킷에 몰아넣고, 체인의 모든 위치를 하나씩 지워 본다.
 *          같은 구조를 실제 해시로 재현하려면 운이 필요하므로 여기서는 충돌을 강제한다.
 */
SW_TEST_CASE( DataStructureTest, HashMapEraseFixesCollisionChainAtEveryPosition )
{
    constexpr int32 kCount = 8;

    for ( int32 eraseTarget = 0; eraseTarget < kCount; ++eraseTarget )
    {
        sw::unordered_map<int32, int32, AlwaysCollideHasher> map;
        for ( int32 key = 0; key < kCount; ++key )
        {
            map[key] = key * 100;
        }

        SW_REQUIRE_EQUAL( size_t( kCount ), map.size() );

        SW_EXPECT_EQUAL( size_t( 1 ), map.erase( eraseTarget ) );
        SW_EXPECT_EQUAL( size_t( kCount - 1 ), map.size() );
        SW_EXPECT_FALSE( ContainerUtil::contains( map, eraseTarget ) );

        // 지우지 않은 키는 전부 제 값으로 남아 있어야 한다.
        for ( int32 key = 0; key < kCount; ++key )
        {
            if ( key == eraseTarget )
                continue;
            auto iter = map.find( key );
            SW_EXPECT_TRUE_MSG( iter != map.end(), "지우지 않은 키가 사라졌습니다 — 체인 고치기가 어긋났습니다" );
            SW_EXPECT_EQUAL( key * 100, iter->second );
        }

        // 지운 자리에 다시 넣어도 체인이 성하다.
        map[eraseTarget] = eraseTarget * 100 + 7;
        SW_EXPECT_EQUAL( size_t( kCount ), map.size() );
        for ( int32 key = 0; key < kCount; ++key )
        {
            auto iter = map.find( key );
            SW_REQUIRE_TRUE( iter != map.end() );
            SW_EXPECT_EQUAL( key == eraseTarget ? key * 100 + 7 : key * 100, iter->second );
        }
    }
}

/**
 * @brief [DataStructureTest] 충돌 체인을 전부 지워도 끝까지 일관된다
 * @details 위 검사는 한 번 지운 직후만 본다. 이쪽은 지우는 순서를 바꿔 가며 끝까지 비운다 —
 *          swap-and-pop 은 매번 배열 끝의 원소를 옮기므로, 어긋남이 있으면 여러 번 지운 뒤에야
 *          드러나는 경우가 있다.
 */
SW_TEST_CASE( DataStructureTest, HashMapEraseAllInSeveralOrdersStaysConsistent )
{
    constexpr int32 kCount = 12;

    // 앞에서부터 / 뒤에서부터 / 건너뛰며 — 세 순서 모두 같은 결과여야 한다.
    for ( int32 orderType = 0; orderType < 3; ++orderType )
    {
        sw::unordered_map<int32, int32, AlwaysCollideHasher> map;
        sw::vector<int32>                                    listRemaining;
        for ( int32 key = 0; key < kCount; ++key )
        {
            map[key] = key * 3;
            listRemaining.push_back( key );
        }

        while ( listRemaining.empty() == false )
        {
            size_t pickIndex = 0;
            if ( orderType == 1 )
                pickIndex = listRemaining.size() - 1;
            else if ( orderType == 2 )
                pickIndex = listRemaining.size() / 2;

            const int32 key = listRemaining[pickIndex];
            listRemaining.erase( listRemaining.begin() + static_cast<ptrdiff_t>( pickIndex ) );

            SW_REQUIRE_EQUAL( size_t( 1 ), map.erase( key ) );
            SW_EXPECT_EQUAL( listRemaining.size(), map.size() );

            for ( int32 remaining : listRemaining )
            {
                auto iter = map.find( remaining );
                SW_EXPECT_TRUE_MSG( iter != map.end(), "남아 있어야 할 키가 사라졌습니다" );
                SW_EXPECT_EQUAL( remaining * 3, iter->second );
            }
        }
        SW_EXPECT_TRUE( map.empty() );
    }
}

/**
 * @brief [DataStructureTest] 2 의 거듭제곱이 아닌 `reserve` 뒤에 여러 번 자라고 반을 지워도 조회가 맞다
 * @details 버킷 번호는 `hash % 버킷 수` 가 아니라 곱 · 접기 · 마스크로 뽑는다 — 그래서 버킷 수는 늘 2 의 거듭제곱이어야 하고,
 *          `reserve( 1000 )` 은 1024 로 올라간다(올리기를 빠뜨리면 마스크가 버킷 일부만 가리켜 체인이 길어진다).
 *          지우기는 마지막 원소를 옮겨 오며 그 원소의 버킷 체인을 고치는데, 그 버킷도 같은 함수로 찾아야 한다 — 한 곳만
 *          `%` 로 남으면 옮긴 원소가 사라진다. 실제 해시(흩어진 64비트 키)로 여러 크기를 지나가며 셋 다 본다.
 */
SW_TEST_CASE( DataStructureTest, HashMapOddReserveGrowAndEraseStaysConsistent )
{
    auto mixKey = []( uint64 value )
    {
        value += sw::RandomMix::kGoldenRatio64;
        return sw::RandomMix::mix64( value );
    };
    constexpr uint64 kCount = 5000;

    sw::unordered_map<uint64, uint64> map;
    sw::unordered_set<uint64>         uniqueSet;
    map.reserve( 1000 );
    uniqueSet.reserve( 1000 );
    for ( uint64 index = 0; index < kCount; ++index )
    {
        map.emplace( mixKey( index ), index );
        uniqueSet.insert( mixKey( index ) );
    }
    SW_REQUIRE_EQUAL( size_t( kCount ), map.size() );
    SW_REQUIRE_EQUAL( size_t( kCount ), uniqueSet.size() );

    // 셋에 하나씩 지운다 — 지울 때마다 배열 끝의 원소가 옮겨 온다.
    for ( uint64 index = 0; index < kCount; index += 3 )
    {
        SW_EXPECT_EQUAL( size_t( 1 ), map.erase( mixKey( index ) ) );
        SW_EXPECT_EQUAL( size_t( 1 ), uniqueSet.erase( mixKey( index ) ) );
    }

    uint32 wrongCount = 0;
    for ( uint64 index = 0; index < kCount; ++index )
    {
        const bool bErased   = ( index % 3 ) == 0;
        const auto iter      = map.find( mixKey( index ) );
        const bool bInMap    = iter != map.end() && iter->second == index;
        const bool bInSet    = ContainerUtil::contains( uniqueSet, mixKey( index ) );
        const bool bExpected = bErased == false;
        if ( bInMap != bExpected || bInSet != bExpected )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );

    // 지운 자리에 다시 넣으면 전부 찾는다.
    for ( uint64 index = 0; index < kCount; index += 3 )
    {
        map.emplace( mixKey( index ), index + 1 );
    }
    for ( uint64 index = 0; index < kCount; ++index )
    {
        const auto iter = map.find( mixKey( index ) );
        if ( iter == map.end() || iter->second != ( ( index % 3 ) == 0 ? index + 1 : index ) )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );
}

/**
 * @brief [DataStructureTest] 해시맵은 많이 지운 뒤에도 남은 키만 찾고, `clear()` 뒤에 다시 채워 쓸 수 있다
 */
SW_TEST_CASE( DataStructureTest, HashMapKeepsKeysAcrossEraseClearAndRefill )
{
    auto mixKey = []( uint64 value )
    {
        value += sw::RandomMix::kGoldenRatio64;
        return sw::RandomMix::mix64( value );
    };
    constexpr uint64 kCount = 3000;

    sw::unordered_map<uint64, uint64> map;
    for ( uint64 index = 0; index < kCount; ++index )
    {
        map.emplace( mixKey( index ), index );
    }
    for ( uint64 index = 100; index < kCount; ++index )
    {
        map.erase( mixKey( index ) );
    }
    SW_REQUIRE_EQUAL( size_t( 100 ), map.size() );

    uint32 wrongCount = 0;
    for ( uint64 index = 0; index < kCount; ++index )
    {
        const auto iter   = map.find( mixKey( index ) );
        const bool bFound = iter != map.end() && iter->second == index;
        if ( bFound != ( index < 100 ) )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );

    map.clear();
    SW_EXPECT_TRUE( map.empty() );
    SW_EXPECT_FALSE( ContainerUtil::contains( map, mixKey( 0 ) ) );

    for ( uint64 index = 0; index < 64; ++index )
    {
        map.emplace( mixKey( index ), index + 1 );
    }
    for ( uint64 index = 0; index < 64; ++index )
    {
        const auto iter = map.find( mixKey( index ) );
        if ( iter == map.end() || iter->second != index + 1 )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );
}

/**
 * @brief [DataStructureTest] 문자열 키 해시는 `string` · `string_view` · C 문자열에서 같은 값이고, 서로 다른 키는 갈린다
 * @details 해시 컨테이너의 이종 조회(`find( string_view )`)는 세 모양이 같은 바이트에 같은 해시를 낼 때만 맞다 — 하나라도
 *          다르면 넣은 키를 다른 모양으로 못 찾는다. 해시는 8 바이트씩 읽으므로 끝 자투리(0 ~ 7 바이트)와 길이만 다른 키
 *          (`"a"` · `"a\0"`)도 본다.
 */
SW_TEST_CASE( DataStructureTest, StringHashAgreesAcrossKeyFormsAndSeparatesKeys )
{
    const sw::DefaultHash<sw::string> hasher{};
    sw::unordered_set<uint64>         uniqueHash;
    for ( uint32 length = 0; length < 40; ++length )
    {
        sw::string text;
        for ( uint32 index = 0; index < length; ++index )
        {
            text.push_back( static_cast<utf8>( 'a' + ( ( index * 7 + length ) % 26 ) ) );
        }
        const size_t fromString  = hasher( text );
        const size_t fromView    = hasher( sw::string_view( text.data(), text.size() ) );
        const size_t fromCString = hasher( text.c_str() );
        SW_EXPECT_EQUAL( fromString, fromView );
        SW_EXPECT_EQUAL( fromString, fromCString );
        uniqueHash.insert( static_cast<uint64>( fromString ) );
    }
    SW_EXPECT_EQUAL( size_t( 40 ), uniqueHash.size() );

    const utf8 kWithNul[] = { 'a', '\0' };
    SW_EXPECT_TRUE( hasher( sw::string_view( kWithNul, 1 ) ) != hasher( sw::string_view( kWithNul, 2 ) ) );

    // 끝 자투리만 다른 키 — 8 바이트 묶음 뒤의 한 글자.
    SW_EXPECT_TRUE( hasher( sw::string_view( "abcdefgh1" ) ) != hasher( sw::string_view( "abcdefgh2" ) ) );

    // 조회도 세 모양으로 된다.
    sw::unordered_map<sw::string, int32> mapName;
    mapName.emplace( sw::string( "engine/materials/effects/glass_material.material" ), 7 );
    SW_EXPECT_TRUE( ContainerUtil::find( mapName, sw::string_view( "engine/materials/effects/glass_material.material" ) ) != mapName.end() );
    SW_EXPECT_TRUE( ContainerUtil::contains( mapName, sw::string( "engine/materials/effects/glass_material.material" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::find( mapName, sw::string_view( "engine/materials/glassmaterial.materia" ) ) == mapName.end() );
}

/**
 * @brief [DataStructureTest] `vector::resize( size() + 1 )` 를 되풀이해도 재할당은 로그 번이다
 * @details 용량을 넘을 때 딱 `count` 만 잡으면 한 칸 늘릴 때마다 통째로 옮긴다(N 번에 O(N^2)).
 *          std::vector 처럼 두 배 이상으로 키우면 용량이 바뀌는 횟수는 log2(N) 남짓이다.
 */
SW_TEST_CASE( DataStructureTest, VectorResizeByOneGrowsGeometrically )
{
    sw::vector<uint32> listValue;
    size_t             lastCapacity   = listValue.capacity();
    uint32             capacityChange = 0;
    for ( uint32 index = 0; index < 4096; ++index )
    {
        listValue.resize( listValue.size() + 1 );
        listValue.back() = index;
        if ( listValue.capacity() != lastCapacity )
        {
            ++capacityChange;
            lastCapacity = listValue.capacity();
        }
    }
    SW_EXPECT_EQUAL( size_t( 4096 ), listValue.size() );
    SW_EXPECT_TRUE_MSG( capacityChange <= 14, "resize 가 용량을 기하급수로 늘리지 않습니다" );
    uint32 wrongCount = 0;
    for ( uint32 index = 0; index < 4096; ++index )
    {
        if ( listValue[index] != index )
            ++wrongCount;
    }
    SW_EXPECT_EQUAL( 0u, wrongCount );

    // 한 번에 크게 늘리면 딱 그만큼 — 빈 벡터의 `resize( n )` 은 넘치게 잡지 않는다.
    sw::vector<uint32> listOnce;
    listOnce.resize( 1000 );
    SW_EXPECT_EQUAL( size_t( 1000 ), listOnce.capacity() );
}

/**
 * @brief [DataStructureTest] `try_emplace` 는 키가 있으면 인자를 건드리지 않고, 값을 괄호로 만든다. `map::upper_bound` 가 스칼라 키로 동작한다.
 * @details `try_emplace` 가 값을 먼저 만들어 넣어 보고 되돌리면 키가 있어도 옮겨 받은 인자가 없어지고, 중괄호로 만들면 `try_emplace( k, 5 )` 가
 *          원소 하나(5)짜리 벡터가 된다. `map` 비교자의 (키, 원소) 쪽이 키에서 `.first` 를 읽으면 스칼라 키로 `upper_bound` 가 컴파일되지 않는다.
 */
SW_TEST_CASE( DataStructureTest, TryEmplaceKeepsArgumentsAndMapUpperBound )
{
    sw::unordered_map<int32, sw::unique_ptr<int32>> mapOwned;
    mapOwned.try_emplace( 1, sw::make_unique<int32>( 10 ) );

    sw::unique_ptr<int32> pSecond = sw::make_unique<int32>( 20 );
    const auto            result  = mapOwned.try_emplace( 1, std::move( pSecond ) );
    SW_EXPECT_FALSE( result.second );
    SW_EXPECT_TRUE_MSG( pSecond != nullptr, "키가 있는데 옮겨 받은 인자가 사라졌습니다" );
    SW_EXPECT_EQUAL( 10, *mapOwned.find( 1 )->second );

    sw::unordered_map<int32, sw::vector<int32>> mapKeyToList;
    mapKeyToList.try_emplace( 7, size_t{ 5 } );
    SW_EXPECT_EQUAL( 5u, static_cast<uint32>( mapKeyToList.find( 7 )->second.size() ) );

    sw::map<int32, int32> mapSorted;
    mapSorted.insert( { 10, 1 } );
    mapSorted.insert( { 20, 2 } );
    mapSorted.insert( { 30, 3 } );
    const auto upper = mapSorted.upper_bound( 20 );
    SW_REQUIRE_TRUE( upper != mapSorted.end() );
    SW_EXPECT_EQUAL( 30, upper->first );
}

/**
 * @brief [UnorderedMapTest] `reserve( n )` 뒤 서로 다른 키 n 개를 넣는 동안 할당이 없다 — 버킷과 밀집 배열을 함께 잡는다(감사 C-9, 언리얼 `TMap::Reserve`).
 * @details 버킷만 잡으면 밀집 배열이 넣는 동안 여러 번 키워진다. `unordered_set` 도 같은 모양이라 함께 본다. 배포본은 할당을 셀 수 없어 수를 보지 않는다.
 */
SW_TEST_CASE( UnorderedMapTest, ReservedInsertsDoNotAllocate )
{
    static constexpr uint32           kCount = 1000;
    sw::unordered_map<uint32, uint64> mapValue;
    sw::unordered_set<uint32>         uniqueValue;
    mapValue.reserve( kCount );
    uniqueValue.reserve( kCount );

    uint64 allocationCount = 0;
    {
        const sw::test::ScopedAllocationCount counter;
        for ( uint32 key = 0; key < kCount; ++key )
        {
            if ( key % 2 == 0 )
                mapValue.emplace( key, static_cast<uint64>( key ) * 3u );
            else
                mapValue.insert( { key, static_cast<uint64>( key ) * 3u } );
            uniqueValue.insert( key );
        }
        allocationCount = counter.getCount();
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( kCount ), mapValue.size() );
    SW_EXPECT_EQUAL( static_cast<size_t>( kCount ), uniqueValue.size() );
    if constexpr ( sw::test::ScopedAllocationCount::kCountsAreActive && sw::kUsesStdContainers == false ) // std 색인은 노드마다 할당한다
        SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount );
}

#if !defined( SW_ENABLE_STL_CONTAINER ) // 해시 횟수는 자체 밀집 해시 표의 계약이다(std 구성은 std::unordered_map 그 자체)
/**
 * @brief [UnorderedMapTest] 찾고 없으면 넣는 연산(`try_emplace` · `operator[]` · `insert` · `insert_or_assign`)은 키를 한 번만 해시한다 — 키가 있든 없든.
 * @details `try_emplace` 가 `find` 뒤 `emplace` 로 가면 키를 두 번 해시한다(문자열 키에서 크다). 몸통(`internal::DenseHashTable::getOrCreateNode`)이
 *          찾기와 넣기에 같은 태그를 쓴다. 버킷이 늘 때의 다시 잇기도 노드의 태그를 써서 키를 다시 해시하지 않는다(부하율 1 을 넘겨 넣어 본다).
 */
SW_TEST_CASE( UnorderedMapTest, FindOrInsertHashesTheKeyOnce )
{
    uint32                                    hashCount = 0;
    sw::unordered_map<HashCountingKey, int32> mapValue;

    static constexpr int32 kKeyCount = 40; // 최소 버킷 수(16)를 넘겨 버킷 다시 만들기를 두 번 지난다
    for ( int32 value = 0; value < kKeyCount; ++value )
    {
        mapValue.try_emplace( HashCountingKey{ value, &hashCount }, value );
    }
    SW_EXPECT_EQUAL( static_cast<uint32>( kKeyCount ), hashCount );
    SW_EXPECT_EQUAL( static_cast<size_t>( kKeyCount ), mapValue.size() );

    hashCount         = 0;
    const auto result = mapValue.try_emplace( HashCountingKey{ 7, &hashCount }, 700 );
    SW_EXPECT_FALSE( result.second );
    SW_EXPECT_EQUAL( 7, result.first->second );
    SW_EXPECT_EQUAL( 1u, hashCount );

    hashCount                                    = 0;
    mapValue[HashCountingKey{ 100, &hashCount }] = 1;
    SW_EXPECT_EQUAL( 1u, hashCount );

    hashCount = 0;
    SW_EXPECT_FALSE( mapValue.insert( {
                                          HashCountingKey{ 100, &hashCount },
                                          2
    } )
                         .second );
    SW_EXPECT_EQUAL( 1u, hashCount );

    hashCount = 0;
    SW_EXPECT_FALSE( mapValue.insert_or_assign( HashCountingKey{ 100, &hashCount }, 3 ).second );
    SW_EXPECT_EQUAL( 1u, hashCount );
    SW_EXPECT_EQUAL( 3, mapValue.find( HashCountingKey{ 100, &hashCount } )->second );
}

/**
 * @brief [UnorderedMapTest] 이터레이터로 지우면 키를 해시하지 않고, 돌며 지운 뒤에도 남은 원소가 모두 찾힌다
 * @details 예전에는 이터레이터가 가리키는 키로 다시 찾아 지웠다(해시 + 체인의 키 비교).
 */
SW_TEST_CASE( UnorderedMapTest, EraseByIteratorDoesNotHashTheKey )
{
    uint32                                    hashCount = 0;
    sw::unordered_map<HashCountingKey, int32> mapValue;
    static constexpr int32                    kKeyCount = 100;
    for ( int32 value = 0; value < kKeyCount; ++value )
    {
        mapValue.try_emplace( HashCountingKey{ value, &hashCount }, value );
    }

    hashCount = 0;
    for ( auto it = mapValue.begin(); it != mapValue.end(); )
    {
        if ( it->second % 3 == 0 )
            it = mapValue.erase( it );
        else
            ++it;
    }
    SW_EXPECT_EQUAL( 0u, hashCount );
    for ( int32 value = 0; value < kKeyCount; ++value )
    {
        const auto found = mapValue.find( HashCountingKey{ value, &hashCount } );
        SW_EXPECT_EQUAL( value % 3 != 0, found != mapValue.end() );
        SW_EXPECT_TRUE( found == mapValue.end() || found->second == value );
    }

    sw::unordered_set<int32> uniqueValue;
    for ( int32 value = 0; value < kKeyCount; ++value )
    {
        uniqueValue.insert( value );
    }
    for ( auto it = uniqueValue.begin(); it != uniqueValue.end(); )
    {
        it = *it % 2 == 0 ? uniqueValue.erase( it ) : ++it;
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( kKeyCount / 2 ), uniqueValue.size() );
    for ( int32 value = 0; value < kKeyCount; ++value )
    {
        SW_EXPECT_EQUAL( value % 2 != 0, ContainerUtil::contains( uniqueValue, value ) );
    }
}

/**
 * @brief [UnorderedSetTest] `unordered_set` 도 지우고 비운 뒤 다시 채워도 조회가 맞는다(`unordered_map` 과 같은 몸통).
 */
SW_TEST_CASE( UnorderedSetTest, EraseClearAndRefillKeepLookupsCorrect )
{
    sw::unordered_set<int32> uniqueValue;
    for ( int32 value = 0; value < 100; ++value )
    {
        uniqueValue.insert( value );
    }
    for ( int32 value = 10; value < 100; ++value )
    {
        uniqueValue.erase( value );
    }
    SW_EXPECT_EQUAL( size_t( 10 ), uniqueValue.size() );
    for ( int32 value = 0; value < 10; ++value )
    {
        SW_EXPECT_TRUE( ContainerUtil::contains( uniqueValue, value ) );
    }
    SW_EXPECT_FALSE( ContainerUtil::contains( uniqueValue, 50 ) );

    uniqueValue.clear();
    SW_EXPECT_TRUE( uniqueValue.empty() );
    SW_EXPECT_TRUE( uniqueValue.insert( 5 ).second );
    SW_EXPECT_TRUE( ContainerUtil::contains( uniqueValue, 5 ) );
}
#endif

/**
 * @brief [MapTest] 범위 삽입 · 범위 구축은 키 순서로 정렬하고, 같은 키는 먼저 온 것(있던 원소, 그다음 입력 순서)만 남긴다.
 * @details 범위 삽입은 꼬리에 붙여 안정 정렬 · 병합하는 O(n log n) 이다(감사 C-9). 안정 정렬이 아니면 입력의 뒤쪽 중복이 남을 수 있다. `set` 도 같은 길이다.
 */
SW_TEST_CASE( MapTest, RangeBuildKeepsTheFirstOfEqualKeys )
{
    const sw::vector<sw::pair<int32, int32>> listInput{
        {3, 1},
        {5, 2},
        {1, 3},
        {3, 4},
        {2, 5},
        {1, 6},
        {3, 7}
    };

    const sw::map<int32, int32> mapBuilt( listInput.begin(), listInput.end() );
    SW_REQUIRE_EQUAL( 4u, mapBuilt.size() );
    SW_EXPECT_EQUAL( 3, mapBuilt.at( 1 ) );
    SW_EXPECT_EQUAL( 5, mapBuilt.at( 2 ) );
    SW_EXPECT_EQUAL( 1, mapBuilt.at( 3 ) );
    SW_EXPECT_EQUAL( 2, mapBuilt.at( 5 ) );

    sw::map<int32, int32> mapGrown{
        {5, 50},
        {4, 40}
    };
    mapGrown.insert( listInput.begin(), listInput.end() );
    SW_REQUIRE_EQUAL( 5u, mapGrown.size() );
    SW_EXPECT_EQUAL( 50, mapGrown.at( 5 ) ); // 있던 원소가 이긴다
    SW_EXPECT_EQUAL( 40, mapGrown.at( 4 ) );
    SW_EXPECT_EQUAL( 1, mapGrown.at( 3 ) );
    int32 previousKey = 0;
    for ( const auto& entry : mapGrown )
    {
        SW_EXPECT_TRUE( entry.first > previousKey );
        previousKey = entry.first;
    }

    // 정렬 구간(16)을 넘는 입력 — 병합 단계를 지나도 같은 키는 먼저 온 값이 남는다.
    sw::vector<sw::pair<int32, int32>> listLong;
    for ( int32 index = 0; index < 200; ++index )
    {
        listLong.emplace_back( ( index * 7 ) % 37, index );
    }
    sw::map<int32, int32> mapLong{
        { 36, -1 }
    };
    mapLong.insert( listLong.begin(), listLong.end() );
    SW_REQUIRE_EQUAL( 37u, mapLong.size() );
    SW_EXPECT_EQUAL( -1, mapLong.at( 36 ) );
    for ( int32 index = 0; index < 37; ++index )
    {
        if ( ( index * 7 ) % 37 != 36 )
            SW_EXPECT_EQUAL( index, mapLong.at( ( index * 7 ) % 37 ) ); // 7 과 37 이 서로소라 첫 37 개가 키를 한 번씩 덮는다
    }

    sw::set<int32>          uniqueGrown{ 3, 1, 3 };
    const sw::vector<int32> listMore{ 4, 0, 1, 4, 2 };
    uniqueGrown.insert( listMore.begin(), listMore.end() );
    SW_REQUIRE_EQUAL( 5u, uniqueGrown.size() );
    int32 expected = 0;
    for ( const int32 value : uniqueGrown )
    {
        SW_EXPECT_EQUAL( expected, value );
        ++expected;
    }
}

#if !defined( SW_ENABLE_STL_CONTAINER ) // 이터레이터 세대 검사는 자체 구현에만 있다
/**
 * @brief [DataStructureTest] 정렬 컨테이너 이터레이터 세대 — 삽입 · 삭제 뒤 옛 이터레이터를 쓰면 검사 구성에서 단언하고, 돌려받은 이터레이터는 그대로 쓴다
 */
SW_TEST_CASE( DataStructureTest, SortedIteratorGenerationCatchesUseAfterChange )
{
    sw::map<int32, int32> map;
    // 옛 이터레이터가 가리키는 자리가 살아 있게 용량을 미리 만든다(`clear` 는 용량을 남긴다) — 세대 단언만 본다
    for ( int32 key = 0; key < 16; ++key )
    {
        map[key] = 0;
    }
    map.clear();
    for ( int32 key = 0; key < 8; ++key )
    {
        map[key] = key * 10;
    }

    for ( auto it = map.begin(); it != map.end(); )
    {
        if ( it->first % 2 == 0 )
            it = map.erase( it );
        else
            ++it;
    }
    SW_EXPECT_EQUAL( size_t( 4 ), map.size() );

    // 이미 있는 키를 넣는 것은 자리를 옮기지 않는다.
    auto kept = map.find( 1 );
    SW_EXPECT_FALSE( map.insert( { 3, 0 } ).second );
    SW_EXPECT_EQUAL( 10, kept->second );
    SW_EXPECT_EQUAL( 7, map.rbegin()->first );

    // 바깥 벡터가 다시 할당되거나 맵을 옮기고 맞바꿔도 맵 이터레이터는 산다(std 와 같다). 세대를 맵 객체로 읽으면 ASan 이 해제 뒤 사용으로 멈춘다.
    sw::vector<sw::map<int32, int32>> listOuter;
    listOuter.emplace_back( sw::map<int32, int32>{
        {1, 10},
        {2, 20},
        {3, 30}
    } );
    auto         innerIt       = listOuter[0].begin();
    const size_t outerCapacity = listOuter.capacity();
    while ( listOuter.capacity() == outerCapacity )
    {
        listOuter.emplace_back();
    }
    ++innerIt;
    SW_EXPECT_EQUAL( 20, innerIt->second );
    sw::map<int32, int32> mapMoved = std::move( listOuter[0] );
    SW_EXPECT_EQUAL( 20, innerIt->second );
    sw::map<int32, int32> mapSwapped{
        { 7, 70 }
    };
    mapMoved.swap( mapSwapped );
    ++innerIt;
    SW_EXPECT_EQUAL( 30, innerIt->second );
    ++innerIt;
    SW_EXPECT_TRUE( innerIt == mapSwapped.end() );

    sw::test::ScopedAssertCapture capture;
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 옛 이터레이터 역참조 단언은 이 테스트가 보려는 대상이다
    auto stale                              = map.find( 3 );
    map[0]                                  = 1; // 정렬 벡터는 뒤 원소를 민다 — std 트리는 제자리지만 계약은 약한 쪽이다
    [[maybe_unused]] const int32 movedValue = stale->second;
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
}

/**
 * @brief [DataStructureTest] 해시 컨테이너 이터레이터 세대 — erase 뒤 옛 이터레이터를 역참조하면 검사 구성에서 단언하고, erase(it) 가 돌려준 이터레이터 · 삽입 뒤 이터레이터는 그대로 쓴다
 */
SW_TEST_CASE( DataStructureTest, HashIteratorGenerationCatchesUseAfterErase )
{
    sw::unordered_map<int32, int32> map;
    for ( int32 key = 0; key < 8; ++key )
    {
        map[key] = key * 10;
    }

    // 지우며 도는 정석 — erase(it) 가 다음(옮겨 온) 원소를 돌려준다. 단언이 없어야 한다.
    for ( auto it = map.begin(); it != map.end(); )
    {
        if ( it->first % 2 == 0 )
            it = map.erase( it );
        else
            ++it;
    }
    SW_EXPECT_EQUAL( size_t( 4 ), map.size() );

    // 이미 있는 키에 쓰는 것은 원소를 옮기지 않아 세대를 올리지 않는다.
    auto kept = map.find( 1 );
    SW_REQUIRE_TRUE( kept != map.end() );
    map[3] = 31;
    SW_EXPECT_EQUAL( 10, kept->second );

    sw::test::ScopedAssertCapture capture;
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 옛 이터레이터 역참조 단언은 이 테스트가 보려는 대상이다
    auto stale = map.find( 7 );        // 밀집 배열 0 번 — 지우면 마지막 원소(3)가 이 자리로 와 범위 안을 읽는다(세대 단언만 센다)
    SW_REQUIRE_TRUE( stale != map.end() );
    (void)map.erase( 7 );
    [[maybe_unused]] const int32 movedValue = stale->second; // 지운 자리로 옮겨 온 원소를 읽을 수 있어 세대가 달라 단언한다
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );

    // 새 키 삽입은 밀집 배열 버퍼를 옮길 수 있어 세대를 올린다(범위 for 가 쥔 원소 참조가 놓아 준 버퍼를 가리키는 꼴).
    auto beforeInsert = map.find( 5 );
    SW_REQUIRE_TRUE( beforeInsert != map.end() );
    map[100]                                   = 1000;
    [[maybe_unused]] const int32 insertedValue = beforeInsert->second;
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, capture.getCount() );

    sw::unordered_set<int32> uniqueSet{ 1, 2, 3 };
    auto                     setStale = uniqueSet.find( 2 );
    uniqueSet.clear();
    uniqueSet.insert( 1 ); // 같은 번호 자리를 다시 채워 범위 안을 읽게 한다 — 세대 단언만 본다
    uniqueSet.insert( 2 );
    uniqueSet.insert( 3 );
    [[maybe_unused]] const int32 uniqueStaleValue = *setStale;
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 3u, capture.getCount() );
}

/**
 * @brief [DataStructureTest] vector 반복자 세대 — 범위 for 안의 push_back 은 용량이 남아도 다음 전진에서 단언하고, 인덱스 순회 · 돌려받은 반복자는 그대로 쓴다
 */
SW_TEST_CASE( DataStructureTest, VectorIteratorGenerationCatchesUseAfterChange )
{
    sw::vector<int32> list{ 0, 1, 2 };
    list.reserve( 16 ); // 버퍼가 그대로여도 잡는지 본다(용량에 따라 결과가 갈리지 않는다)

    // erase(it) 가 돌려준 반복자로 잇는 정석은 단언이 없어야 한다.
    for ( auto it = list.begin(); it != list.end(); )
    {
        if ( *it == 1 )
            it = list.erase( it );
        else
            ++it;
    }
    SW_EXPECT_EQUAL( size_t( 2 ), list.size() );

    // 인덱스 순회 안의 push_back 은 반복자가 없어 단언이 없다.
    const size_t countBefore = list.size();
    for ( size_t index = 0; index < countBefore; ++index )
    {
        list.push_back( list[index] + 10 );
    }
    SW_EXPECT_EQUAL( size_t( 4 ), list.size() );

    // 바깥 벡터가 다시 할당되거나 안쪽 벡터를 옮기고 맞바꿔도 안쪽 반복자는 산다(std 와 같다). 세대 칸이 힙 버퍼를 따라가서다.
    // 세대 칸을 벡터 객체 안에 두면 바깥 재할당 뒤 반복자가 놓아 준 버퍼를 읽어 ASan 이 해제 뒤 사용으로 멈춘다.
    sw::vector<sw::vector<int32>> listOuter;
    listOuter.emplace_back( sw::vector<int32>{ 1, 2, 3 } );
    auto         innerIt       = listOuter[0].begin();
    const size_t outerCapacity = listOuter.capacity();
    while ( listOuter.capacity() == outerCapacity )
    {
        listOuter.emplace_back();
    }
    ++innerIt;
    SW_EXPECT_EQUAL( 2, *innerIt );
    sw::vector<int32> listMoved = std::move( listOuter[0] );
    SW_EXPECT_EQUAL( 2, *innerIt );
    sw::vector<int32> listSwapped{ 7, 8 };
    listMoved.swap( listSwapped );
    ++innerIt;
    SW_EXPECT_EQUAL( 3, *innerIt );
    ++innerIt;
    SW_EXPECT_TRUE( innerIt == listSwapped.end() );

    sw::test::ScopedAssertCapture capture;
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 순회 중 push_back 뒤 전진 단언은 이 테스트가 보려는 대상이다
    auto stale = list.begin();
    list.push_back( 99 );
    ++stale;
    if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
}

#endif
SW_TEST_FILE_END()
