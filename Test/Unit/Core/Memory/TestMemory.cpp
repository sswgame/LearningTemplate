#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Int32MemoryCallbacks.h"
#include "Core/Memory/LinearAllocator.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/Memory/PoolAllocator.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestMemory )

/**
 * @brief [MemoryTest] Memory 기본 할당/해제, SIMD 정렬 할당(allocateAligned) 및 메모리 유틸 검증
 */
SW_TEST_CASE( MemoryTest, LowLevelMemoryAllocAndAlignment )
{
    // 1) 기본 할당 / 해제
    void* pRawPtr = sw::Memory::allocate( 512 );
    SW_REQUIRE_NOT_NULL( pRawPtr );

    sw::Memory::set( pRawPtr, 0, 512 );
    const uint8* pBytePointer = static_cast<const uint8*>( pRawPtr );
    for ( size_t slotIndex = 0; slotIndex < 512; ++slotIndex )
    {
        SW_EXPECT_EQUAL( 0u, static_cast<uint32>( pBytePointer[slotIndex] ) );
    }

    sw::Memory::free( pRawPtr );

    // 2) SIMD 정렬 할당 (64바이트 캐시라인 정렬)
    void* pAligned64 = sw::Memory::allocateAligned( 256, 64 );
    SW_REQUIRE_NOT_NULL( pAligned64 );
    SW_EXPECT_EQUAL( 0u, reinterpret_cast<uintptr_t>( pAligned64 ) % 64 );

    // 메모리 복사 및 비교 검증
    const utf8* kSamplePattern = "CoreMemoryAlignmentVerification";
    sw::Memory::copy( pAligned64, kSamplePattern, 32 );
    SW_EXPECT_EQUAL( 0, sw::Memory::compare( pAligned64, kSamplePattern, 32 ) );

    sw::Memory::free( pAligned64 ); // 정렬 블록도 해제 길은 하나다
}

/**
 * @brief [MemoryTest] 16 보다 작은 정렬 요청도 헤더가 있는 구성에서는 16 정렬 주소를 준다 - 바로 앞의 `alignas( 16 )` 헤더가 8 mod 16 주소에 놓이지 않는다
 */
SW_TEST_CASE( MemoryTest, SmallAlignmentKeepsTheHeaderAligned )
{
    if ( sw::Memory::getAllocationHeaderSize() == 0 )
        return; // 배포 구성은 헤더가 없어 요청 정렬만 지킨다
    sw::vector<void*> listBlock;
    for ( size_t size = 1; size <= 64; ++size )
    {
        void* pBlock = sw::Memory::allocateAligned( size, 8 );
        SW_REQUIRE_NOT_NULL( pBlock );
        SW_EXPECT_EQUAL( 0u, reinterpret_cast<uintptr_t>( pBlock ) % 16u );
        listBlock.push_back( pBlock );
    }
    for ( void* pBlock : listBlock )
    {
        sw::Memory::free( pBlock );
    }
}

/**
 * @brief [MemoryTest] 재할당은 앞쪽 바이트와 옛 블록의 용도 태그를 남기고, nullptr · 0 은 할당 · 해제다
 */
SW_TEST_CASE( MemoryTest, ReallocateKeepsContentsAndTag )
{
    using namespace sw;
    constexpr size_t kOldSize = 24;
    constexpr size_t kNewSize = 4096;
    void*            pBlock   = nullptr;
    {
        const ScopedMemoryTag memoryScope{ MemoryTag::Audio };
        pBlock = Memory::reallocate( nullptr, kOldSize );
    }
    SW_REQUIRE_NOT_NULL( pBlock );
    SW_EXPECT_TRUE( Memory::getAllocationSize( pBlock ) >= kOldSize );
    Memory::set( pBlock, 0x5A, kOldSize );

    const ScopedMemoryTag memoryScope{ MemoryTag::Physics };
    const int64           audioBytes = Memory::getThreadLiveBytes( MemoryTag::Audio );
    void*                 pGrown     = Memory::reallocate( pBlock, kNewSize );
    SW_REQUIRE_NOT_NULL( pGrown );
    for ( size_t byteIndex = 0; byteIndex < kOldSize; ++byteIndex )
    {
        SW_EXPECT_EQUAL( 0x5Au, static_cast<uint32>( static_cast<const uint8*>( pGrown )[byteIndex] ) );
    }
    if constexpr ( kMemoryTagScopesEnabled )
        SW_EXPECT_EQUAL( static_cast<int64>( kNewSize - kOldSize ), Memory::getThreadLiveBytes( MemoryTag::Audio ) - audioBytes );
    SW_EXPECT_NULL( Memory::reallocate( pGrown, 0 ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, Memory::getAllocationSize( nullptr ) );
}

/**
 * @brief [MemoryTest] `int` 크기 콜백은 넘치는 요청을 거절하고, 거절한 재할당은 옛 블록을 남긴다(SQLite `sqlite3_mem_methods` 계약)
 */
SW_TEST_CASE( MemoryTest, Int32CallbacksRejectSizesThatDoNotFit )
{
    using namespace sw;
    SW_EXPECT_EQUAL( 0, Int32MemoryCallbacks::roundUpSize( 0 ) );
    SW_EXPECT_EQUAL( 8, Int32MemoryCallbacks::roundUpSize( 1 ) );
    SW_EXPECT_EQUAL( 16, Int32MemoryCallbacks::roundUpSize( 16 ) );
    SW_EXPECT_EQUAL( 0, Int32MemoryCallbacks::roundUpSize( 0x7FFFFFFF ) );
    SW_EXPECT_NULL( Int32MemoryCallbacks::allocate( 0 ) );

    void* pBlock = Int32MemoryCallbacks::allocate( 16 );
    SW_REQUIRE_NOT_NULL( pBlock );
    SW_EXPECT_NULL( Int32MemoryCallbacks::reallocate( pBlock, 0 ) );
    SW_EXPECT_TRUE( Int32MemoryCallbacks::getAllocationSize( pBlock ) >= 16 );
    Memory::free( pBlock );
}

/**
 * @brief [MemoryTest] PoolAllocator 및 TypedPoolAllocator 할당, 해제, 재활용 및 클리어 검증
 */
SW_TEST_CASE( MemoryTest, PoolAllocatorAndTypedPool )
{
    // 1) PoolAllocator 기본 할당 & 해제 & 프리리스트 재활용
    sw::PoolAllocator pool( 64, sw::MemoryTag::EngineMisc, 4 );

    void* pBlock1 = pool.allocate();
    void* pBlock2 = pool.allocate();
    void* pBlock3 = pool.allocate();
    SW_REQUIRE_NOT_NULL( pBlock1 );
    SW_REQUIRE_NOT_NULL( pBlock2 );
    SW_REQUIRE_NOT_NULL( pBlock3 );

    pool.free( pBlock2 );
    void* pBlock2Reused = pool.allocate();
    SW_EXPECT_EQUAL( pBlock2, pBlock2Reused );

    pool.free( pBlock1 );
    pool.free( pBlock2Reused );
    pool.free( pBlock3 );

    pool.clear();

    // 2) TypedPoolAllocator 수명주기 및 생성/소멸 검증
    struct TestPoolObject
    {
        int32 _value{ 0 };
        bool* _pDestructFlag{ nullptr };
        TestPoolObject( int32 value, bool* pFlag )
            : _value{ value }
            , _pDestructFlag{ pFlag }
        {
        }
        ~TestPoolObject()
        {
            if ( _pDestructFlag != nullptr )
                *_pDestructFlag = true;
        }
    };

    bool                                   bDestroyed = false;
    sw::TypedPoolAllocator<TestPoolObject> typedPool( sw::MemoryTag::EngineMisc, 8 );

    TestPoolObject* pObject = typedPool.create( 999, &bDestroyed );
    SW_REQUIRE_NOT_NULL( pObject );
    SW_EXPECT_EQUAL( 999, pObject->_value );
    SW_EXPECT_FALSE( bDestroyed );

    typedPool.destroy( pObject );
    SW_EXPECT_TRUE( bDestroyed );

    typedPool.clear();
}

/**
 * @brief [MemoryTest] 풀의 청크 · 청크 표는 블록을 받은 쪽의 태그 스코프가 아니라 풀을 지을 때 준 용도로 잡힌다(청크는 여러 호출자가 함께 쓴다)
 */
SW_TEST_CASE( MemoryTest, PoolAllocatorChunksUseThePoolTag )
{
    using namespace sw;
    constexpr size_t kBlockSize      = 64;
    constexpr uint32 kBlocksPerChunk = 4;
    PoolAllocator    pool{ kBlockSize, MemoryTag::Scene, kBlocksPerChunk };

    const ScopedMemoryTag callerScope{ MemoryTag::Game };
    const int64           sceneBytes = Memory::getThreadLiveBytes( MemoryTag::Scene );
    const int64           gameBytes  = Memory::getThreadLiveBytes( MemoryTag::Game );
    void* const           pBlock     = pool.allocate(); // 첫 블록이 청크 표와 청크를 잡는다
    SW_REQUIRE_NOT_NULL( pBlock );
    if constexpr ( kMemoryTagScopesEnabled )
    {
        SW_EXPECT_TRUE( Memory::getThreadLiveBytes( MemoryTag::Scene ) - sceneBytes >= static_cast<int64>( kBlockSize * kBlocksPerChunk ) );
        SW_EXPECT_EQUAL( gameBytes, Memory::getThreadLiveBytes( MemoryTag::Game ) );
    }
    pool.free( pBlock );
}

/**
 * @brief [MemoryTest] PoolAllocator 다중 청크 확장, 징검다리 해제, 재할당 및 클리어 스트레스 검증
 */
SW_TEST_CASE( MemoryTest, PoolAllocatorMultiChunkStress )
{
    constexpr size_t kBlockSize      = 32;
    constexpr uint32 kBlocksPerChunk = 8;
    constexpr size_t kAllocCount     = 64; // 8개 청크 생성

    sw::PoolAllocator pool( kBlockSize, sw::MemoryTag::EngineMisc, kBlocksPerChunk );
    sw::vector<void*> listBlock;
    listBlock.reserve( kAllocCount );

    // 1) 64개 블록 할당
    for ( size_t index = 0; index < kAllocCount; ++index )
    {
        void* pBlock = pool.allocate();
        SW_REQUIRE_NOT_NULL( pBlock );
        sw::Memory::set( pBlock, static_cast<uint8>( index ), kBlockSize );
        listBlock.push_back( pBlock );
    }

    // 2) 짝수 인덱스 32개 블록 해제
    for ( size_t index = 0; index < kAllocCount; index += 2 )
    {
        pool.free( listBlock[index] );
    }

    // 3) 32개 재할당
    sw::vector<void*> listReused;
    listReused.reserve( kAllocCount / 2 );
    for ( size_t index = 0; index < kAllocCount / 2; ++index )
    {
        void* pReused = pool.allocate();
        SW_REQUIRE_NOT_NULL( pReused );
        listReused.push_back( pReused );
    }

    // 4) 전체 해제 및 클리어
    for ( size_t index = 1; index < kAllocCount; index += 2 )
    {
        pool.free( listBlock[index] );
    }
    for ( void* pBlock : listReused )
    {
        pool.free( pBlock );
    }

    pool.clear();
}

/**
 * @brief [MemoryTest] 반납 순서와 무관하게 번호가 가장 낮은 빈 블록부터 내준다 — 청크를 건너서도
 * @details 변이: LIFO 자유 목록이면 마지막에 반납한 블록(번호 6)부터 돌아온다.
 */
SW_TEST_CASE( MemoryTest, PoolAllocatorHandsOutTheLowestFreeBlock )
{
    sw::PoolAllocator pool{ 32, sw::MemoryTag::EngineMisc, 4 };
    sw::vector<void*> listBlock;
    for ( uint32 index = 0; index < 10; ++index )
    {
        listBlock.push_back( pool.allocate() );
        SW_REQUIRE_NOT_NULL( listBlock.back() );
        SW_EXPECT_EQUAL( index, pool.getBlockIndex( listBlock.back() ) );
    }
    pool.free( listBlock[1] );
    pool.free( listBlock[9] );
    pool.free( listBlock[6] );

    SW_EXPECT_EQUAL( listBlock[1], pool.allocate() );
    SW_EXPECT_EQUAL( listBlock[6], pool.allocate() );
    SW_EXPECT_EQUAL( listBlock[9], pool.allocate() );
}

/**
 * @brief [MemoryTest] 풀이 내주는 블록은 16바이트 정렬이다 (문서가 말하는 그 값)
 * @details 블록 크기도, 청크 헤더도, 기반 할당도 전부 16 이다. 이 값은 SSE 타입을 담아도 되는가를
 *          가르므로(읽는 사람이 직접 패딩을 붙이거나 아예 못 쓴다고 판단한다) 계약으로 못박는다.
 */
SW_TEST_CASE( MemoryTest, PoolAllocatorHandsOutSixteenByteAlignedBlocks )
{
    // 일부러 16 의 배수가 아닌 크기를 준다 — 올림이 도는지 같이 본다.
    sw::PoolAllocator pool{ 20, sw::MemoryTag::EngineMisc, 8 };

    sw::vector<void*> listBlock;
    for ( uint32 index = 0; index < 32; ++index )
    {
        void* pBlock = pool.allocate();
        SW_REQUIRE_NOT_NULL( pBlock );
        SW_EXPECT_TRUE_MSG( ( reinterpret_cast<uintptr_t>( pBlock ) % 16u ) == 0,
                            "풀 블록이 16바이트 정렬이 아니다 — SSE 타입을 담을 수 없다" );
        listBlock.push_back( pBlock );
    }

    // 돌려주고 다시 받아도 정렬은 그대로다(프리 리스트 경로).
    for ( void* pBlock : listBlock )
    {
        pool.free( pBlock );
    }

    for ( uint32 index = 0; index < 32; ++index )
    {
        void* pBlock = pool.allocate();
        SW_REQUIRE_NOT_NULL( pBlock );
        SW_EXPECT_TRUE( ( reinterpret_cast<uintptr_t>( pBlock ) % 16u ) == 0 );
    }
}

#if defined( SW_DO_CHECKS )
/** @brief [MemoryTest] 풀 사용량은 내준 블록 수 · 잡은 청크의 블록 수를 센다(디버그 통계) */
SW_TEST_CASE( MemoryTest, PoolAllocatorReportsUsage )
{
    sw::PoolAllocator pool{ 32, sw::MemoryTag::EngineMisc, 8 };
    SW_EXPECT_EQUAL( 0u, pool.getUsage()._capacityBlockCount );
    void* pFirst = pool.allocate();
    void* pOther = pool.allocate();
    SW_EXPECT_EQUAL( 2u, pool.getUsage()._usedBlockCount );
    SW_EXPECT_EQUAL( 8u, pool.getUsage()._capacityBlockCount );
    pool.free( pFirst );
    SW_EXPECT_EQUAL( 1u, pool.getUsage()._usedBlockCount );
    pool.free( pOther );
}
#endif

/**
 * @brief [MemoryTest] 풀은 받은 정렬(16 보다 큰 것)로 블록을 내준다 - `alignas( 32 )` 컴포넌트 · AVX 타입이 어긋난 주소에 지어지지 않는다
 */
SW_TEST_CASE( MemoryTest, PoolAllocatorHonoursLargerAlignment )
{
    struct alignas( 64 ) WideBlock
    {
        float32 _arrValue[16];
    };
    sw::TypedPoolAllocator<WideBlock> typedPool( sw::MemoryTag::EngineMisc, 4 );
    sw::PoolAllocator                 pool{ 40, sw::MemoryTag::EngineMisc, 4, 32 }; // 블록 크기도 정렬의 배수로 올린다
    for ( uint32 index = 0; index < 12; ++index )
    {
        WideBlock* pWide = typedPool.create();
        SW_REQUIRE_NOT_NULL( pWide );
        SW_EXPECT_EQUAL( 0u, reinterpret_cast<uintptr_t>( pWide ) % 64u );
        void* pBlock = pool.allocate();
        SW_REQUIRE_NOT_NULL( pBlock );
        SW_EXPECT_EQUAL( 0u, reinterpret_cast<uintptr_t>( pBlock ) % 32u );
    }
    typedPool.clear();
    pool.clear();
}

/**
 * @brief [MemoryTest] 검사 구성의 풀은 블록 가운데 주소 · 남의 주소를 반납받지 않는다(청크 시작 표를 이분 탐색해 블록 경계를 본다)
 */
SW_TEST_CASE( MemoryTest, PoolAllocatorRejectsPointerOffABlockBoundary )
{
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive == false )
        return; // 가로채기가 없는 구성은 단언이 멈춘다
    sw::PoolAllocator pool{ 32, sw::MemoryTag::EngineMisc, 4 };
    sw::vector<void*> listBlock;
    for ( uint32 index = 0; index < 9; ++index ) // 청크 셋 - 표가 정렬돼 있어야 가운데 청크도 찾는다
    {
        listBlock.push_back( pool.allocate() );
    }
    uint8 foreign[32]{};
    {
        const sw::test::ScopedAssertCapture capture;
        pool.free( static_cast<uint8*>( listBlock[4] ) + 8 ); // 블록 가운데
        pool.free( foreign );                                 // 어느 청크도 아니다
        SW_EXPECT_EQUAL( 2u, capture.getCount() );
    }
    for ( void* pBlock : listBlock )
    {
        pool.free( pBlock ); // 경계에 선 주소는 모두 받는다
    }
    SW_EXPECT_TRUE( pool.allocate() != nullptr );
}

/**
 * @brief [MemoryTest] 스레드 안전 풀은 여러 스레드가 동시에 할당·해제해도 블록을 겹쳐 주지 않는다
 * @details 잠금은 `UniqueLock{ SpinLock, defer_lock }` 이다 — 이른 반환마다 unlock 을 손으로 적으면 하나만 빠져도
 *          데드락이다. 그 잠금이 상호 배제를 지키는지 본다.
 */
SW_TEST_CASE( MemoryTest, ThreadSafePoolNeverHandsOutTheSameBlockTwice )
{
    sw::PoolAllocator pool{ 32, sw::MemoryTag::EngineMisc, 64 };

    constexpr uint32        kThreadCount     = 4;
    constexpr uint32        kBlocksPerThread = 200;
    sw::vector<sw::thread> listWorker;
    sw::mutex               collectMutex;
    sw::vector<void*>       listAll;

    for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        listWorker.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&]()
        {
            sw::vector<void*> listLocal;
            for ( uint32 index = 0; index < kBlocksPerThread; ++index )
            {
                listLocal.push_back( pool.allocate() );
            }

            sw::ScopedLock<sw::mutex> lock{ collectMutex };
            for ( void* pBlock : listLocal )
            {
                listAll.push_back( pBlock );
            }
        } );
    }
    for ( sw::thread& worker : listWorker )
    {
        worker.join();
    }

    SW_EXPECT_EQUAL( static_cast<size_t>( kThreadCount * kBlocksPerThread ), listAll.size() );

    // 같은 주소를 두 번 내줬으면 두 소유자가 같은 메모리를 쓴다.
    sw::VectorUtil::sort( listAll );
    uint32 duplicateCount = 0;
    for ( size_t index = 1; index < listAll.size(); ++index )
    {
        if ( listAll[index] == listAll[index - 1] )
            ++duplicateCount;
    }
    SW_EXPECT_TRUE_MSG( duplicateCount == 0, "풀이 같은 블록을 두 번 내줬다" );
}

/**
 * @brief [MemoryTest] 스레드 안전 풀에 여러 스레드가 할당과 반납을 섞어 넣어도 자유 목록이 깨지지 않는다
 * @details 자유 목록 잠금이 스핀(`SpinLock`)이다 — 넣기(반납)와 빼기(할당)가 겹치는 모양을 두드린다. 목록이 깨지면 같은 블록을 두 번 주거나
 *          (Debug) 반납 검사가 단언한다. 끝에 모두 반납한 뒤 한 번에 다시 받은 블록이 서로 다르면 목록이 온전하다.
 */
SW_TEST_CASE( MemoryTest, ThreadSafePoolSurvivesInterleavedAllocateAndFree )
{
    sw::PoolAllocator pool{ 32, sw::MemoryTag::EngineMisc, 16 };

    constexpr uint32        kThreadCount = 4;
    constexpr uint32        kRoundCount  = 2000;
    constexpr uint32        kHeldCount   = 8;
    sw::vector<sw::thread> listWorker;
    sw::atomic<uint32>      failureCount{ 0 };

    for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        listWorker.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [&pool, &failureCount, threadIndex]()
        {
            void* arrHeld[kHeldCount] = {};
            for ( uint32 round = 0; round < kRoundCount; ++round )
            {
                const uint32 slot = round % kHeldCount;
                if ( arrHeld[slot] != nullptr )
                {
                    // 받은 동안 다른 스레드가 같은 블록을 받았으면 써 둔 표시가 바뀐다.
                    if ( *static_cast<uint32*>( arrHeld[slot] ) != threadIndex )
                        failureCount.fetch_add( 1, std::memory_order_relaxed );
                    pool.free( arrHeld[slot] );
                }
                arrHeld[slot] = pool.allocate();
                if ( arrHeld[slot] == nullptr )
                {
                    failureCount.fetch_add( 1, std::memory_order_relaxed );
                    continue;
                }
                *static_cast<uint32*>( arrHeld[slot] ) = threadIndex;
            }
            for ( void* pBlock : arrHeld )
            {
                pool.free( pBlock );
            }
        } );
    }
    for ( sw::thread& worker : listWorker )
    {
        worker.join();
    }
    SW_EXPECT_EQUAL( 0u, failureCount.load() );

    // 모두 반납했다 — 다시 받는 블록끼리 겹치지 않아야 한다.
    sw::vector<void*> listAll;
    for ( uint32 index = 0; index < kThreadCount * kHeldCount; ++index )
    {
        listAll.push_back( pool.allocate() );
    }
    sw::VectorUtil::sort( listAll );
    uint32 duplicateCount = 0;
    for ( size_t index = 1; index < listAll.size(); ++index )
    {
        if ( listAll[index] == listAll[index - 1] )
            ++duplicateCount;
    }
    SW_EXPECT_TRUE_MSG( duplicateCount == 0, "섞어 넣은 뒤 자유 목록이 같은 블록을 두 번 내줬다" );
}

/**
 * @brief [MemoryTest] 담을 수 없는 크기는 주소를 만들어 주지 않는다
 * @details 할당기 둘이 모두 `size + 무언가` 로 크기를 정한다 — `size` 가 크면 그 합이 **뒤집혀
 *          작아진다.** 그러면 (1) 요청보다 작은 블록이 잡히고, (2) `오프셋 + size <= 용량` 검사가
 *          통과해 블록 밖을 가리키는 주소가 정상 할당인 척 돌아간다. 쓰는 순간 남의 메모리다.
 *          이런 크기는 어차피 할당될 수 없으므로 nullptr 로 끝내는 것이 맞다.
 */
SW_TEST_CASE( MemoryTest, AbsurdSizesReturnNullInsteadOfAWrappedBlock )
{
    constexpr size_t kNearMax = ~size_t( 0 ) - 8;

    // 1) 선형 할당기 — `size + alignment` 가 뒤집히면 작은 블록을 끝없이 늘린다.
    {
        sw::LinearAllocator linear{ 4096 };
        SW_EXPECT_TRUE_MSG( linear.allocate( kNearMax, 64 ) == nullptr,
                            "담을 수 없는 크기에 주소를 돌려줬습니다" );
        SW_EXPECT_TRUE( linear.allocate( ~size_t( 0 ), 16 ) == nullptr );

        void* pSmall = linear.allocate( 128, 16 );
        SW_EXPECT_TRUE( pSmall != nullptr );
        SW_EXPECT_TRUE( reinterpret_cast<uintptr_t>( pSmall ) % 16 == 0 );
    }

    // 2) 바닥의 Memory — 헤더 크기를 더하다 뒤집히면 헤더 쓰기가 곧바로 범위를 넘는다.
    {
        SW_EXPECT_TRUE( sw::Memory::allocate( ~size_t( 0 ) ) == nullptr );
        SW_EXPECT_TRUE( sw::Memory::allocateAligned( ~size_t( 0 ), 64 ) == nullptr );

        void* pSmall = sw::Memory::allocate( 64 );
        SW_REQUIRE_TRUE( pSmall != nullptr );
        sw::Memory::free( pSmall );
    }
}

/**
 * @brief [MemoryTest] 원소 개수 × 크기가 뒤집히면 던진다 — 작은 블록을 내주지 않는다
 * @details `sw::Allocator<T>::allocate( n )` 은 `n * sizeof( T )` 로 바이트 수를 구한다. 그 곱이
 *          뒤집히면 요청보다 훨씬 작은 블록이 잡히고, 호출부는 원소 n 개를 쓸 수 있다고 믿고
 *          그 밖으로 나간다. 한계는 `vector::max_size()` 와 같은 `SIZE_MAX / sizeof(T)` 다.
 *          표준 할당기가 같은 자리에서 던지는 이유가 이것이다.
 */
SW_TEST_CASE( MemoryTest, AllocatorRejectsElementCountThatOverflows )
{
    sw::Allocator<int64> allocator;

    // sizeof(int64) == 8 이므로 max_size 는 SIZE_MAX/8 이다. 그 위는 곱이 뒤집힌다.
    const size_t overflowingCount = ( ~size_t( 0 ) / 8 ) + 1;

    bool bThrew = false;
    try
    {
        int64* pMemory = allocator.allocate( overflowingCount );
        allocator.deallocate( pMemory, overflowingCount );
    }
    catch ( const std::bad_alloc& )
    {
        bThrew = true;
    }
    SW_EXPECT_TRUE_MSG( bThrew, "곱이 뒤집히는 개수에 블록을 내줬습니다 — 호출부가 그 밖으로 나갑니다" );

    // vector 가 말하는 한계와 실제로 같은 자리인지 못박는다.
    sw::vector<int64> listValue;
    SW_EXPECT_EQUAL( ~size_t( 0 ) / sizeof( int64 ), listValue.max_size() );

    bool bReserveThrew = false;
    try
    {
        listValue.reserve( overflowingCount );
    }
    catch ( const std::bad_alloc& )
    {
        bReserveThrew = true;
    }
    SW_EXPECT_TRUE_MSG( bReserveThrew, "vector 가 max_size 를 넘는 reserve 를 받아들였습니다" );
    SW_EXPECT_TRUE( listValue.empty() );

    // 평범한 크기는 그대로 된다 — "다 막는다" 로 굳지 않는다.
    listValue.reserve( 16 );
    listValue.push_back( 42 );
    SW_EXPECT_EQUAL( size_t( 1 ), listValue.size() );
    SW_EXPECT_EQUAL( int64( 42 ), listValue[0] );
}

/**
 * @brief [MemoryTest] 풀의 자유 목록이 고리가 되지 않는지 검증(회귀 가드)
 * @details 같은 블록을 두 번 반납하면 `_pNext` 가 자기 자신을 가리켜 목록이 자기 고리가 된다 —
 *          그 뒤 모든 할당이 같은 블록을 돌려주고, 서로 다른 두 객체가 같은 주소에 앉는다(파괴 경로의
 *          check-then-set 경쟁이 이렇게 드러난다).
 *
 *          Debug 에서는 `PoolAllocator::free` 가 두 번째 반납 그 자리에서 단언으로
 *          멈춘다(표식 하나로 O(1) 에 본다 — 목록을 훑으면 해제가 O(n) 이 된다). 그 단언은
 *          프로세스를 세우므로 테스트로 부를 수 없고, 여기서는 정상 순환이 그대로인지를
 *          지킨다: 한 바퀴 돌린 뒤 새로 받은 블록들이 전부 다른 주소여야 한다.
 */
SW_TEST_CASE( MemoryTest, PoolFreeListDoesNotLoopAfterChurn )
{
    constexpr uint32  kBlockCount = 16;
    sw::PoolAllocator pool{ 64, sw::MemoryTag::EngineMisc, kBlockCount };

    sw::vector<void*> listBlock;
    listBlock.reserve( kBlockCount );
    for ( uint32 index = 0; index < kBlockCount; ++index )
    {
        void* pBlock = pool.allocate();
        SW_REQUIRE_NOT_NULL( pBlock );
        listBlock.push_back( pBlock );
    }

    for ( void* pBlock : listBlock )
    {
        pool.free( pBlock );
    }

    sw::unordered_set<void*> uniqueFresh;
    for ( uint32 index = 0; index < kBlockCount; ++index )
    {
        void* pBlock = pool.allocate();
        SW_REQUIRE_NOT_NULL( pBlock );
        uniqueFresh.insert( pBlock );
    }

    // 고리가 생겼으면 여기가 1 이 된다.
    SW_EXPECT_EQUAL( size_t( kBlockCount ), uniqueFresh.size() );
}

namespace
{
    struct alignas( 64 ) CacheLineAlignedInternal
    {
        uint8 _value{ 7 };
    };

    struct alignas( 16 ) SixteenAlignedInternal
    {
        float32 _arrValue[4]{ 1.f, 2.f, 3.f, 4.f };
    };

    /**
     * @brief 할당 관찰자 테스트의 기록입니다. 다른 스레드(로거 등)도 같은 관찰자를 지나므로 테스트가 고른 크기의 블록만 셉니다.
     */
    struct AllocationObserverRecordInternal
    {
        static constexpr size_t kProbeSize = 777773; ///< 다른 코드가 우연히 잡지 않을 크기

        static sw::atomic<const void*> s_pLastAllocated;
        static sw::atomic<uint32>      s_allocateCount;
        static sw::atomic<uint32>      s_freeCount;
        static sw::atomic<const void*> s_pWatchedFree; ///< 이 주소의 해제만 센다

        static void onAllocate( const void* pPointer, size_t size, sw::MemoryTag )
        {
            if ( size != kProbeSize )
                return;
            s_pLastAllocated.store( pPointer );
            s_allocateCount.fetch_add( 1 );
        }

        static void onFree( const void* pPointer, sw::MemoryTag )
        {
            if ( pPointer != nullptr && pPointer == s_pWatchedFree.load() )
                s_freeCount.fetch_add( 1 );
        }
    };

    sw::atomic<const void*> AllocationObserverRecordInternal::s_pLastAllocated{ nullptr };
    sw::atomic<uint32>      AllocationObserverRecordInternal::s_allocateCount{ 0 };
    sw::atomic<uint32>      AllocationObserverRecordInternal::s_freeCount{ 0 };
    sw::atomic<const void*> AllocationObserverRecordInternal::s_pWatchedFree{ nullptr };
} // namespace

/**
 * @brief [MemoryTest] `make_unique` 로 만든 과정렬 타입은 제 정렬로 잡히고, 소유자가 같은 힙 계열로 푼다.
 * @details 잡기와 풀기가 다른 힙 계열이면 힙이 깨진다(16 바이트 정렬 타입은 MSVC 의 `max_align_t` 가 8 이라 해제만 정렬 해제 `_aligned_free` 가 되는 식).
 *          64 바이트 정렬 타입(`ParallelGroup` 등)이 16 바이트 정렬로 잡히는 일도 이 반복이 잡는다.
 */
SW_TEST_CASE( MemoryTest, MakeUniqueHonoursOverAlignmentAndFreesWithTheSameHeap )
{
    for ( uint32 repeat = 0; repeat < 32; ++repeat )
    {
        sw::unique_ptr<CacheLineAlignedInternal> pLine = sw::make_unique<CacheLineAlignedInternal>();
        SW_REQUIRE_NOT_NULL( pLine.get() );
        SW_EXPECT_EQUAL( 0u, static_cast<uint32>( reinterpret_cast<uintptr_t>( pLine.get() ) % 64 ) );
        SW_EXPECT_EQUAL( 7u, static_cast<uint32>( pLine->_value ) );

        sw::unique_ptr<SixteenAlignedInternal> pSixteen = sw::make_unique<SixteenAlignedInternal>();
        SW_REQUIRE_NOT_NULL( pSixteen.get() );
        SW_EXPECT_EQUAL( 0u, static_cast<uint32>( reinterpret_cast<uintptr_t>( pSixteen.get() ) % 16 ) );
    }

    // 컨테이너(`sw::Allocator`)도 원소 정렬을 지킨다.
    sw::vector<CacheLineAlignedInternal> listLine;
    listLine.resize( 5 );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( reinterpret_cast<uintptr_t>( listLine.data() ) % 64 ) );
}

namespace
{
    /** @brief 기본 정렬 기반 형식입니다(과정렬 파생을 기반 포인터로 지우는 테스트). */
    struct DefaultAlignedBaseInternal
    {
        int32 _baseValue{ 3 };
        virtual ~DefaultAlignedBaseInternal() = default;
    };

    /** @brief 64 바이트 정렬 파생 형식입니다. 정렬 할당으로 잡히고 기반 해제자로 풀린다. */
    struct alignas( 64 ) OverAlignedDerivedInternal final : public DefaultAlignedBaseInternal
    {
        int32 _derivedValue{ 9 };
    };
} // namespace

/**
 * @brief [MemoryTest] 해제 길이 하나라 정렬 블록 · 과정렬 파생을 기반 포인터로 지우는 소유자도 같은 `Memory::free` 로 푼다
 * @details 예전에는 정렬 해제 짝(`freeAligned`)이 달라 기반 해제자로의 변환을 컴파일 오류로 막았다. ASan · CRT 디버그 힙이 잘못된 해제를 잡는다.
 */
SW_TEST_CASE( MemoryTest, OverAlignedDerivedFreesThroughBaseOwner )
{
    for ( uint32 repeat = 0; repeat < 16; ++repeat )
    {
        sw::unique_ptr<DefaultAlignedBaseInternal> pBase = sw::make_unique<OverAlignedDerivedInternal>();
        SW_REQUIRE_NOT_NULL( pBase.get() );
        SW_EXPECT_EQUAL( 0u, static_cast<uint32>( reinterpret_cast<uintptr_t>( pBase.get() ) % 64 ) );
        SW_EXPECT_EQUAL( 3, pBase->_baseValue );
    }

    void* pAligned = sw::Memory::allocateAligned( 100, 256 );
    SW_REQUIRE_NOT_NULL( pAligned );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( reinterpret_cast<uintptr_t>( pAligned ) % 256 ) );
    sw::Memory::free( pAligned );
}

/**
 * @brief [MemoryTest] `makeFixedCountArray` 는 원소를 값 초기화하고 정렬을 지키며, `make_unique<T[]>` 도 같은 경로로 잡는다
 */
SW_TEST_CASE( MemoryTest, NewArrayValueInitializesAndKeepsAlignment )
{
    sw::FixedCountArray<CacheLineAlignedInternal, 5> arrAligned = sw::makeFixedCountArray<CacheLineAlignedInternal, 5>();
    SW_REQUIRE_NOT_NULL( arrAligned.get() );
    for ( uint32 index = 0; index < 5; ++index )
    {
        SW_EXPECT_EQUAL( 0u, static_cast<uint32>( reinterpret_cast<uintptr_t>( arrAligned.get() + index ) % 64 ) );
        SW_EXPECT_EQUAL( 7u, static_cast<uint32>( arrAligned.get()[index]._value ) );
    }
    arrAligned.reset();

    sw::unique_ptr<uint64[]> arrWord = sw::make_unique<uint64[]>( 33 );
    SW_REQUIRE_NOT_NULL( arrWord.get() );
    for ( uint32 index = 0; index < 33; ++index )
    {
        SW_EXPECT_EQUAL( 0ull, arrWord[index] );
    }
}

/**
 * @brief [MemoryTest] 할당 관찰자는 관찰 중에 잡힌 블록의 해제만 알린다
 * @details 외부 프로파일러(Tracy)는 짝 없는 해제를 받으면 기록을 멈춘다. 관찰자를 걸기 전에 잡은 블록을 나중에 풀 때 알리면 안 된다.
 *          배포본은 헤더가 없어 관찰자를 지원하지 않는다(아무것도 알리지 않는다).
 */
SW_TEST_CASE( MemoryTest, AllocationObserverSeesOnlyBlocksAllocatedWhileAttached )
{
    using Record = AllocationObserverRecordInternal;
    static constexpr sw::MemoryAllocationHook kObserver{ &Record::onAllocate, &Record::onFree };
    // 센 값은 정적이다 — 회차(`--test-repeat`)마다 0 에서 시작한다
    Record::s_allocateCount.store( 0 );
    Record::s_freeCount.store( 0 );
    Record::s_pLastAllocated.store( nullptr );

    void* pBefore = sw::Memory::allocate( Record::kProbeSize );
    SW_REQUIRE_NOT_NULL( pBefore );

    sw::Memory::AllocationObserverSubscription registration = sw::Memory::registerAllocationObserver( &kObserver );
    Record::s_pWatchedFree.store( pBefore );
    sw::Memory::free( pBefore );
    [[maybe_unused]] const uint32 freeOfUnobserved = Record::s_freeCount.load();

    void* pDuring = sw::Memory::allocate( Record::kProbeSize );
    SW_REQUIRE_NOT_NULL( pDuring );
    Record::s_pWatchedFree.store( pDuring );
    sw::Memory::free( pDuring );
    registration.reset();

#if defined( SW_SHIPPING )
    SW_EXPECT_EQUAL( 0u, Record::s_allocateCount.load() );
    SW_EXPECT_EQUAL( 0u, Record::s_freeCount.load() );
#else
    SW_EXPECT_EQUAL( 0u, freeOfUnobserved );
    SW_EXPECT_EQUAL( 1u, Record::s_allocateCount.load() );
    SW_EXPECT_TRUE( Record::s_pLastAllocated.load() == pDuring );
    SW_EXPECT_EQUAL( 1u, Record::s_freeCount.load() );
#endif

    // 뗀 뒤에는 아무것도 오지 않는다.
    void* pAfter = sw::Memory::allocate( Record::kProbeSize );
    sw::Memory::free( pAfter );
#if !defined( SW_SHIPPING )
    SW_EXPECT_EQUAL( 1u, Record::s_allocateCount.load() );
#endif
}

/**
 * @brief [MemoryTest] MemoryBlock 은 옮기면 원본이 비고 블록은 그대로이며, 소멸 · 이동 대입 · `release` 뒤의 해제가 블록을 한 번씩만 푼다 — 정렬해 잡은 블록도 같은 해제로 풀린다
 * @details 정렬 블록은 사용자 주소 앞에 채움이 있어 풀 때 머리에서 원래 주소를 되찾는다. 풀리지 않거나(누수) 빈 원본까지 풀면(두 번 해제) 관찰자가 센 수가 어긋난다.
 */
SW_TEST_CASE( MemoryTest, MemoryBlockMovesOwnershipAndFreesEachBlockOnce )
{
    using Record = AllocationObserverRecordInternal;
    static constexpr sw::MemoryAllocationHook kObserver{ &Record::onAllocate, &Record::onFree };
    static constexpr size_t                   kAlignment = 64;
    Record::s_allocateCount.store( 0 );
    Record::s_freeCount.store( 0 );
    Record::s_pLastAllocated.store( nullptr );
    Record::s_pWatchedFree.store( nullptr );
    sw::Memory::AllocationObserverSubscription registration = sw::Memory::registerAllocationObserver( &kObserver );
    {
        sw::MemoryBlock block = sw::MemoryBlock::allocateAligned( Record::kProbeSize, kAlignment );
        SW_REQUIRE_TRUE( block.isValid() );
        void* const pData = block.get();
        SW_EXPECT_EQUAL( size_t{ 0 }, reinterpret_cast<size_t>( pData ) % kAlignment );
        Record::s_pWatchedFree.store( pData );

        const sw::MemoryBlock moved{ std::move( block ) };
        SW_EXPECT_FALSE( block.isValid() );
        SW_EXPECT_TRUE( moved.get() == pData );
        SW_EXPECT_EQUAL( 0u, Record::s_freeCount.load() ); // 옮기기는 풀지 않는다
    }
    SW_EXPECT_EQUAL( 1u, Record::s_allocateCount.load() );
    SW_EXPECT_EQUAL( 1u, Record::s_freeCount.load() ); // 블록을 쥔 쪽의 소멸만 풀었다

    // 이동 대입: 받는 쪽이 쥐고 있던 블록을 먼저 푼다.
    sw::MemoryBlock target = sw::MemoryBlock::allocate( Record::kProbeSize );
    Record::s_pWatchedFree.store( target.get() );
    sw::MemoryBlock   source  = sw::MemoryBlock::allocateAligned( Record::kProbeSize, kAlignment );
    void* const       pSource = source.get();
    target                    = std::move( source );
    SW_EXPECT_EQUAL( 2u, Record::s_freeCount.load() );
    SW_EXPECT_TRUE( target.get() == pSource );
    SW_EXPECT_FALSE( source.isValid() );

    // release 는 소유권을 내려놓는다 — 받은 쪽이 같은 `Memory::free` 로 푼다(정렬 블록도).
    void* const pReleased = target.release();
    SW_EXPECT_FALSE( target.isValid() );
    SW_EXPECT_TRUE( pReleased == pSource );
    Record::s_pWatchedFree.store( pReleased );
    sw::Memory::free( pReleased );
    SW_EXPECT_EQUAL( 3u, Record::s_freeCount.load() );
    SW_EXPECT_EQUAL( 3u, Record::s_allocateCount.load() );
    registration.reset();
}

/** @brief [MemoryTest] 재는 구간은 들어올 때의 태그로 남긴 것만 센다 — 놓은 것 · 다른 태그 · 안쪽에서 잰 것은 세지 않는다 */
SW_TEST_CASE( MemoryTest, AllocationMeterCountsRetainedBytesOfItsTag )
{
    if ( sw::kMemoryTagScopesEnabled == false )
        return;
    const sw::ScopedMemoryTag outerScope{ sw::MemoryTag::Material };
    void*                     pKept      = nullptr;
    void*                     pNested    = nullptr;
    void*                     pOther     = nullptr;
    uint64                    innerBytes = 0;
    uint64                    outerBytes = 0;
    {
        const sw::ScopedAllocationMeter outer;
        pKept = sw::Memory::allocate( 100 );
        sw::Memory::free( sw::Memory::allocate( 5000 ) );
        {
            const sw::ScopedMemoryTag textureScope{ sw::MemoryTag::Texture };
            pOther = sw::Memory::allocate( 700 );
        }
        {
            const sw::ScopedAllocationMeter inner;
            pNested    = sw::Memory::allocate( 30 );
            innerBytes = inner.getRetainedBytes();
        }
        outerBytes = outer.getRetainedBytes();
    }
    sw::Memory::free( pKept );
    sw::Memory::free( pNested );
    sw::Memory::free( pOther );
    SW_EXPECT_EQUAL( uint64{ 30 }, innerBytes );
    SW_EXPECT_EQUAL( uint64{ 100 }, outerBytes );
}

namespace
{
    /** @brief 놓인 횟수를 셉니다. */
    struct SmartProbeInternal
    {
        sw::atomic<uint32>* _pDestroyCount;
        explicit SmartProbeInternal( sw::atomic<uint32>* pDestroyCount )
            : _pDestroyCount{ pDestroyCount }
        {
        }
        ~SmartProbeInternal() { _pDestroyCount->fetch_add( 1 ); }
    };

    struct SmartSelfInternal : public sw::enable_shared_from_this<SmartSelfInternal>
    {
        int32 _value{ 5 };
    };

    struct alignas( 64 ) SmartThrowingInternal
    {
        SmartThrowingInternal() { throw std::bad_alloc(); }
    };

    static_assert( sizeof( sw::unique_ptr<int32> ) == sizeof( void* ) );
    static_assert( std::is_nothrow_move_constructible_v<sw::unique_ptr<int32>> && std::is_nothrow_move_constructible_v<sw::shared_ptr<int32>> );
    static_assert( std::is_copy_constructible_v<sw::unique_ptr<int32>> == false );
    static_assert( sw::is_bitwise_relocatable_v<sw::unique_ptr<int32>> && sw::is_bitwise_relocatable_v<sw::shared_ptr<int32>> && sw::is_bitwise_relocatable_v<sw::weak_ptr<int32>> );
    static_assert( std::is_convertible_v<sw::unique_ptr<OverAlignedDerivedInternal>, sw::unique_ptr<DefaultAlignedBaseInternal>> );
    static_assert( std::is_convertible_v<sw::unique_ptr<DefaultAlignedBaseInternal>, sw::unique_ptr<OverAlignedDerivedInternal>> == false );
    static_assert( std::is_convertible_v<sw::shared_ptr<DefaultAlignedBaseInternal>, sw::shared_ptr<OverAlignedDerivedInternal>> == false );
} // namespace

/**
 * @brief [MemoryTest] shared_ptr · weak_ptr 의 참조 수, 만료, 자기 대입, 별칭
 */
SW_TEST_CASE( MemoryTest, SharedAndWeakCountsExpireAndSurviveSelfAssignment )
{
    sw::atomic<uint32>               destroyCount{ 0 };
    sw::weak_ptr<SmartProbeInternal> weak;
    {
        sw::shared_ptr<SmartProbeInternal> first  = sw::make_shared<SmartProbeInternal>( &destroyCount );
        sw::shared_ptr<SmartProbeInternal> second = first;
        weak                                      = first;
        SW_EXPECT_EQUAL( 2, static_cast<int32>( first.use_count() ) ); // 약한 참조는 세지 않는다

        sw::shared_ptr<SmartProbeInternal>& self = first;
        first                                    = self;
        first                                    = std::move( self );
        SW_REQUIRE_TRUE( first != nullptr );
        SW_EXPECT_EQUAL( 2, static_cast<int32>( first.use_count() ) );

        second.reset();
        SW_EXPECT_TRUE( weak.lock() == first );
        SW_EXPECT_EQUAL( 0u, destroyCount.load() );
    }
    SW_EXPECT_EQUAL( 1u, destroyCount.load() );
    SW_EXPECT_TRUE( weak.expired() );
    SW_EXPECT_TRUE( weak.lock() == nullptr );

    int32                       borrowed = 3;
    const sw::shared_ptr<int32> alias( sw::shared_ptr<int32>{}, &borrowed );
    SW_EXPECT_TRUE( alias.get() == &borrowed );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( alias.use_count() ) );
}

/**
 * @brief [MemoryTest] unique_ptr 의 자기 이동 · shared_ptr 로 넘기기, 해제자, shared_from_this, make_shared 가 던질 때
 */
SW_TEST_CASE( MemoryTest, UniqueOwnershipDeletersAndSharedFromThis )
{
    sw::atomic<uint32> destroyCount{ 0 };
    {
        sw::unique_ptr<SmartProbeInternal>  owner = sw::make_unique<SmartProbeInternal>( &destroyCount );
        sw::unique_ptr<SmartProbeInternal>& self  = owner;
        owner                                     = std::move( self );
        SW_REQUIRE_TRUE( owner != nullptr );

        const sw::shared_ptr<SmartProbeInternal> shared = std::move( owner );
        SW_EXPECT_TRUE( owner == nullptr );
        SW_EXPECT_EQUAL( 1, static_cast<int32>( shared.use_count() ) );
        SW_EXPECT_EQUAL( 0u, destroyCount.load() );
    }
    SW_EXPECT_EQUAL( 1u, destroyCount.load() );

    const sw::shared_ptr<int32> empty = sw::unique_ptr<int32>{};
    SW_EXPECT_EQUAL( 0, static_cast<int32>( empty.use_count() ) );

    int32  value        = 0;
    int32* pDeletedWith = nullptr;
    {
        const sw::shared_ptr<const void> custom( &value, [&pDeletedWith]( int32* pValue )
        { pDeletedWith = pValue; } );
    }
    SW_EXPECT_TRUE( pDeletedWith == &value ); // 해제자는 받은 형식 그대로의 포인터를 받는다

    sw::weak_ptr<SmartSelfInternal> weakSelf;
    {
        const sw::shared_ptr<SmartSelfInternal> object = sw::make_shared<SmartSelfInternal>();
        const sw::shared_ptr<SmartSelfInternal> again  = object->shared_from_this();
        SW_EXPECT_TRUE( again == object );
        SW_EXPECT_EQUAL( 2, static_cast<int32>( object.use_count() ) );
        weakSelf = again;
    }
    SW_EXPECT_TRUE( weakSelf.expired() ); // 객체 안의 약한 참조는 객체를 살리지 않는다

    bool bThrew = false;
    try
    {
        (void)sw::make_shared<SmartThrowingInternal>();
    }
    catch ( const std::bad_alloc& )
    {
        bThrew = true;
    }
    SW_EXPECT_TRUE( bThrew );
}

/**
 * @brief [MemoryTest] 여러 스레드가 놓고 `lock` 해도 값은 한 번만 지워진다
 */
SW_TEST_CASE( MemoryTest, SharedPointerReleasesOnceAcrossThreads )
{
    constexpr uint32 kThreadCount = 4;
    constexpr uint32 kRoundCount  = 200;

    sw::atomic<uint32> destroyCount{ 0 };
    for ( uint32 round = 0; round < kRoundCount; ++round )
    {
        sw::shared_ptr<SmartProbeInternal>     object = sw::make_shared<SmartProbeInternal>( &destroyCount );
        const sw::weak_ptr<SmartProbeInternal> weak   = object;
        sw::vector<sw::thread>                listWorker;
        for ( uint32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
        {
            listWorker.emplace_back( sw::ThreadTestAccess::getKey(), "TestWorker", [pHeld = object, weak]() mutable
            {
                pHeld.reset();
                const sw::shared_ptr<SmartProbeInternal> pLocked = weak.lock(); // 마지막 해제와 겹친다
            } );
        }
        object.reset();
        for ( sw::thread& worker : listWorker )
        {
            worker.join();
        }
        SW_REQUIRE_TRUE( weak.expired() );
    }
    SW_EXPECT_EQUAL( kRoundCount, destroyCount.load() );
}

SW_TEST_FILE_END()
