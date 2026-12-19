// LockFreeObjectPool — 다른 블록이 나가 있는 동안의 이중 반납 거절, 수명 · 인자 전달, 바닥남과 재획득, 멀티스레드 획득 · 반납, 경합 속 블록 보존, 모든 블록 동시 반납, 자기 블록 판정.
#include "pch.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Task/LockFreeObjectPool.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestLockFreeObjectPool )

using namespace sw;

namespace
{
    /** @brief 살아 있는 개수를 세는 풀 원소 — 소멸자가 두 번 돌면 음수가 된다. */
    struct PoolLifeProbe
    {
        static inline int32 s_liveCount = 0;
        PoolLifeProbe() { ++s_liveCount; }
        ~PoolLifeProbe() { --s_liveCount; }
    };

    struct PooledTestStruct
    {
        int32      _id{ 0 };
        sw::string _message{};

        PooledTestStruct( int32 id, sw::string message )
            : _id{ id }
            , _message{ std::move( message ) }
        {
        }

        ~PooledTestStruct()
        {
            _id = -1;
        }
    };
} // namespace

/**
 * @brief [LockFreeObjectPoolTest] 다른 블록이 나가 있는 동안의 이중 반납도 잡는다 — 같은 블록이 두 번 나가지 않는다
 * @details 이중 반납을 가려내지 못하면 같은 블록이 빈 슬롯 스택에 두 번 들고 소멸자도 두 번 돈다. 그 뒤 두 `acquire` 가 같은 메모리를 받는다.
 *          Debug 의 `SW_LOG_ASSERT` 는 단언 가로채기 안에서 세어지고 그 뒤의 방어 경로가 돈다.
 */
SW_TEST_CASE( LockFreeObjectPoolTest, CatchesDoubleReleaseWhileOthersAreOut )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    test::ScopedAssertCapture assertCapture;
    PoolLifeProbe::s_liveCount = 0;
    {
        sw::LockFreeObjectPool<PoolLifeProbe, 4> pool;
        PoolLifeProbe*                           pFirst  = pool.acquire();
        PoolLifeProbe*                           pSecond = pool.acquire();
        SW_REQUIRE_NOT_NULL( pFirst );
        SW_REQUIRE_NOT_NULL( pSecond );
        PoolLifeProbe* pAlias = pFirst;

        pool.release( pFirst );
        pool.release( pAlias ); // 이중 반납 — 단언 로그를 남기고 거절한다
        SW_EXPECT_NULL( pAlias );
        SW_EXPECT_EQUAL( 1u, pool.getActiveCount() );
        SW_EXPECT_EQUAL( 1, PoolLifeProbe::s_liveCount ); // 소멸자는 한 번만

        // 남은 셋은 모두 다른 블록이고, 넷째는 없다(같은 블록이 자유 목록에 두 번 들었다면 넷째가 나온다).
        PoolLifeProbe* arrTaken[4]{ pool.acquire(), pool.acquire(), pool.acquire(), pool.acquire() };
        SW_EXPECT_NOT_NULL( arrTaken[0] );
        SW_EXPECT_NOT_NULL( arrTaken[1] );
        SW_EXPECT_NOT_NULL( arrTaken[2] );
        SW_EXPECT_NULL( arrTaken[3] );
        SW_EXPECT_TRUE( arrTaken[0] != arrTaken[1] && arrTaken[1] != arrTaken[2] && arrTaken[0] != arrTaken[2] );
        SW_EXPECT_TRUE( arrTaken[0] != pSecond && arrTaken[1] != pSecond && arrTaken[2] != pSecond );

        for ( PoolLifeProbe*& pTaken : arrTaken )
        {
            pool.release( pTaken );
        }
        pool.release( pSecond );
    }
    SW_EXPECT_EQUAL( 0, PoolLifeProbe::s_liveCount );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}

/**
 * @brief [LockFreeObjectPoolTest] LockFreeObjectPool 기본 수명주기 및 인자 전달 검증
 */
SW_TEST_CASE( LockFreeObjectPoolTest, Lifecycle )
{
    sw::LockFreeObjectPool<PooledTestStruct, 16> pool;
    SW_EXPECT_EQUAL( 16u, pool.capacity() );
    SW_EXPECT_EQUAL( 0u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( 16u, pool.getAvailableCount() );

    PooledTestStruct* object1 = pool.acquire( 42, sw::string( "Hello Pool" ) );
    SW_REQUIRE_NOT_NULL( object1 );
    SW_EXPECT_EQUAL( 42, object1->_id );
    SW_EXPECT_EQUAL( sw::string( "Hello Pool" ), object1->_message );
    SW_EXPECT_EQUAL( 1u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( 15u, pool.getAvailableCount() );

    PooledTestStruct* object2 = pool.acquire( 100, sw::string( "Second Object" ) );
    SW_REQUIRE_NOT_NULL( object2 );
    SW_EXPECT_EQUAL( 2u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( 14u, pool.getAvailableCount() );

    pool.release( object1 );
    SW_EXPECT_NULL( object1 );
    SW_EXPECT_EQUAL( 1u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( 15u, pool.getAvailableCount() );

    pool.release( object2 );
    SW_EXPECT_NULL( object2 );
    SW_EXPECT_EQUAL( 0u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( 16u, pool.getAvailableCount() );
}

/**
 * @brief [LockFreeObjectPoolTest] LockFreeObjectPool 용량 초과 및 반납 후 재획득 검증
 */
SW_TEST_CASE( LockFreeObjectPoolTest, ExhaustionAndReacquire )
{
    constexpr uint32                        kPoolCap = 4;
    sw::LockFreeObjectPool<int32, kPoolCap> pool;

    int32* items[kPoolCap]{};
    for ( uint32 itemIndex = 0; itemIndex < kPoolCap; ++itemIndex )
    {
        items[itemIndex] = pool.acquire( static_cast<int32>( itemIndex * 10 ) );
        SW_REQUIRE_NOT_NULL( items[itemIndex] );
        SW_EXPECT_EQUAL( static_cast<int32>( itemIndex * 10 ), *items[itemIndex] );
    }

    SW_EXPECT_EQUAL( kPoolCap, pool.getActiveCount() );
    SW_EXPECT_EQUAL( 0u, pool.getAvailableCount() );

    // 용량 초과 시 nullptr 반환 검증
    int32* overflow = pool.acquire( 999 );
    SW_EXPECT_NULL( overflow );

    // 하나 반납 후 즉시 재획득 가능 검증
    pool.release( items[1] );
    SW_EXPECT_NULL( items[1] );
    SW_EXPECT_EQUAL( kPoolCap - 1u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( 1u, pool.getAvailableCount() );

    items[1] = pool.acquire( 777 );
    SW_REQUIRE_NOT_NULL( items[1] );
    SW_EXPECT_EQUAL( 777, *items[1] );
    SW_EXPECT_EQUAL( kPoolCap, pool.getActiveCount() );

    // 전체 반납
    for ( uint32 itemIndex = 0; itemIndex < kPoolCap; ++itemIndex )
    {
        pool.release( items[itemIndex] );
        SW_EXPECT_NULL( items[itemIndex] );
    }

    SW_EXPECT_EQUAL( 0u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( kPoolCap, pool.getAvailableCount() );
}

/**
 * @brief [LockFreeObjectPoolTest] LockFreeObjectPool 멀티스레드 동시 acquire/release 검증
 */
SW_TEST_CASE( LockFreeObjectPoolTest, Concurrent )
{
    constexpr uint32 kCapacity   = 256;
    constexpr int32  kIterations = 1000;
    constexpr int32  kNumThreads = 4;

    sw::LockFreeObjectPool<int32, kCapacity> pool;
    sw::atomic<int32>                        successfulAcquires{ 0 };

    sw::vector<sw::thread> workers;
    for ( int32 threadIndex = 0; threadIndex < kNumThreads; ++threadIndex )
    {
        workers.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&pool, &successfulAcquires, threadIndex]()
        {
            for ( int32 iter = 0; iter < kIterations; ++iter )
            {
                int32* pointer = pool.acquire( threadIndex * 1000 + iter );
                if ( pointer != nullptr )
                {
                    SW_EXPECT_EQUAL( threadIndex * 1000 + iter, *pointer );
                    successfulAcquires.fetch_add( 1, std::memory_order_relaxed );
                    std::this_thread::yield();
                    pool.release( pointer );
                    SW_EXPECT_NULL( pointer );
                }
                else
                {
                    std::this_thread::yield();
                }
            }
        } );
    }

    for ( sw::thread& t : workers )
    {
        t.join();
    }

    SW_EXPECT_TRUE( successfulAcquires.load() > 0 );
    SW_EXPECT_EQUAL( 0u, pool.getActiveCount() );
    SW_EXPECT_EQUAL( kCapacity, pool.getAvailableCount() );
}

/**
 * @brief [LockFreeObjectPoolTest] 경합 속에서 반납된 블록이 하나도 사라지지 않는다
 * @details 빈 슬롯 목록이 유한 큐면 꺼낸 소비자가 순번을 공개하기 전에 반납이 "가득 찼다" 를 받아 블록을 잃을 수 있었다.
 *          슬롯 번호 스택은 반납이 실패하지 않고, ABA 는 머리의 태그가 가른다. 작은 풀에 코어보다 많은 스레드를 붙여
 *          꺼내기 · 넣기가 자주 겹치게 하고, 끝에 풀이 여전히 용량만큼 내주는지 본다.
 */
SW_TEST_CASE( LockFreeObjectPoolTest, LosesNoBlockUnderContention )
{
    constexpr uint32 kCapacity   = 8;
    constexpr int32  kThreads    = 8;
    constexpr int32  kIterations = 20000;

    sw::LockFreeObjectPool<int32, kCapacity> pool;

    sw::vector<sw::thread> workers;
    for ( int32 threadIndex = 0; threadIndex < kThreads; ++threadIndex )
    {
        workers.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&pool]()
        {
            for ( int32 iter = 0; iter < kIterations; ++iter )
            {
                int32* pValue = pool.acquire( iter );
                if ( pValue != nullptr )
                    pool.release( pValue );
            }
        } );
    }
    for ( sw::thread& worker : workers )
    {
        worker.join();
    }

    SW_EXPECT_EQUAL( 0u, pool.getActiveCount() );

    // 용량만큼 다시 내줄 수 있어야 한다. 블록 하나라도 잃었으면 여기서 널이 나온다.
    sw::vector<int32*> listTaken;
    for ( uint32 takeIndex = 0; takeIndex < kCapacity; ++takeIndex )
    {
        int32* pValue = pool.acquire( static_cast<int32>( takeIndex ) );
        if ( pValue != nullptr )
            listTaken.push_back( pValue );
    }
    SW_EXPECT_TRUE_MSG( listTaken.size() == kCapacity,
                        "경합 중 반납된 블록이 사라졌습니다 — 풀이 용량보다 적게 내줍니다" );

    for ( int32*& pValue : listTaken )
    {
        pool.release( pValue );
    }
}

/**
 * @brief [LockFreeObjectPoolTest] 모든 블록을 여러 스레드가 한꺼번에 반납해도 하나도 잃지 않는다
 * @details 빈 슬롯 목록이 다 차는 순간(모든 블록이 돌아오는 순간)이 반납이 기다리다 블록을 잃던 자리다. 다시 용량만큼 서로 다른 블록이 나와야 한다.
 */
SW_TEST_CASE( LockFreeObjectPoolTest, ConcurrentReleaseOfEveryBlockKeepsAllBlocks )
{
    constexpr uint32 kCapacity = 64;
    constexpr uint32 kThreads  = 8;
    constexpr int32  kRounds   = 200;

    sw::LockFreeObjectPool<int32, kCapacity> pool;
    for ( int32 round = 0; round < kRounds; ++round )
    {
        sw::vector<int32*> listTaken;
        for ( uint32 takeIndex = 0; takeIndex < kCapacity; ++takeIndex )
        {
            listTaken.push_back( pool.acquire( static_cast<int32>( takeIndex ) ) );
            SW_REQUIRE_NOT_NULL( listTaken.back() );
        }
        SW_REQUIRE_TRUE( pool.acquire( -1 ) == nullptr );

        // 작업 스레드는 목록을 읽기만 한다. const 로 넘겨야 const 판 operator[] 가 불려 경합 검사가 동시 읽기를 쓰기 겹침으로 보지 않는다
        const sw::vector<int32*>& listShared = listTaken;
        sw::vector<sw::thread>    workers;
        for ( uint32 threadIndex = 0; threadIndex < kThreads; ++threadIndex )
        {
            workers.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&pool, &listShared, threadIndex]()
            {
                for ( uint32 takeIndex = threadIndex; takeIndex < kCapacity; takeIndex += kThreads )
                {
                    int32* pValue = listShared[takeIndex];
                    pool.release( pValue );
                }
            } );
        }
        for ( sw::thread& worker : workers )
        {
            worker.join();
        }
        SW_REQUIRE_EQUAL( 0u, pool.getActiveCount() );
    }

    sw::vector<int32*> listAgain;
    for ( uint32 takeIndex = 0; takeIndex < kCapacity; ++takeIndex )
    {
        int32* pValue = pool.acquire( 0 );
        SW_REQUIRE_NOT_NULL( pValue );
        for ( const int32* pTaken : listAgain )
        {
            SW_REQUIRE_TRUE( pTaken != pValue );
        }
        listAgain.push_back( pValue );
    }
    for ( int32*& pValue : listAgain )
    {
        pool.release( pValue );
    }
}

/**
 * @brief [LockFreeObjectPoolTest] 풀은 자기 블록만 자기 것이라고 말한다
 * @details `release` 가 남의 포인터를 기다리지 않고 가려내는 근거다. 남의 포인터를 "자리가 안 난다" 는
 *          증상으로 알아내면 그 증상이 경합 중인 정상 반납과 구별되지 않아, 코어가 적은 CI 에서 진짜 반납이
 *          그 단언에 걸려 프로세스가 죽는다. 범위와 간격은 기다릴 필요 없이 확정된다.
 */
SW_TEST_CASE( LockFreeObjectPoolTest, OwnsOnlyItsOwnBlocks )
{
    constexpr uint32 kCapacity = 4;

    sw::LockFreeObjectPool<int64, kCapacity> pool;
    sw::LockFreeObjectPool<int64, kCapacity> other;

    SW_EXPECT_FALSE( pool.isOwnerOf( nullptr ) );

    int64 stackValue{ 7 };
    SW_EXPECT_FALSE_MSG( pool.isOwnerOf( &stackValue ), "스택 변수를 자기 블록이라고 말했다" );

    int64* pMine = pool.acquire( 1 );
    SW_REQUIRE_NOT_NULL( pMine );
    SW_EXPECT_TRUE_MSG( pool.isOwnerOf( pMine ), "자기가 내준 블록을 자기 것이 아니라고 말했다" );

    int64* pTheirs = other.acquire( 2 );
    SW_REQUIRE_NOT_NULL( pTheirs );
    SW_EXPECT_FALSE_MSG( pool.isOwnerOf( pTheirs ), "다른 풀의 블록을 자기 것이라고 말했다" );
    SW_EXPECT_FALSE_MSG( other.isOwnerOf( pMine ), "다른 풀의 블록을 자기 것이라고 말했다" );

    // 블록 중간을 가리키는 포인터는 이 풀의 것이 아니다 — 범위만 보고 간격을 안 보면 통과한다.
    const int64* pInterior = reinterpret_cast<const int64*>( reinterpret_cast<const uint8*>( pMine ) + 1 );
    SW_EXPECT_FALSE_MSG( pool.isOwnerOf( pInterior ), "블록 중간을 가리키는 포인터를 자기 블록이라고 말했다" );

    pool.release( pMine );
    other.release( pTheirs );
}

SW_TEST_FILE_END()
