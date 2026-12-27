// ComponentDataPool — 컴포넌트 핫 데이터 칸 저장소: 놓은 칸 다시 쓰기, 두 번 놓기 거절(nogpu).
#include "pch.h"

#include "Engine/World/Object/Component/ComponentDataPool.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestComponentDataPool )

using namespace sw;

struct PoolTestOwner
{
    uint32 _id{ 0 };
};

/** @brief 페이지 계약만 갖춘 가장 작은 페이지입니다(칸 4 개). */
struct PoolTestPage
{
    using Owner = PoolTestOwner;

    static constexpr MemoryTag kMemoryTag = MemoryTag::Scene;
    static constexpr uint32    kSlotShift = 2;
    static constexpr uint32    kSlotCount = 1u << kSlotShift;
    static constexpr uint32    kSlotMask  = kSlotCount - 1u;

    PoolTestOwner* _arrOwner[kSlotCount]{};

    void initializeSlot( uint32 pageIndex, PoolTestOwner* pOwner ) { _arrOwner[pageIndex] = pOwner; }
    void releaseSlot( uint32 pageIndex ) { _arrOwner[pageIndex] = nullptr; }
};

using PoolTestPool = ComponentDataPool<PoolTestPage, 4>;

/**
 * @brief [ComponentDataPoolTest] 이미 놓은 칸을 다시 놓으면 무시하고, 다음 두 컴포넌트가 서로 다른 칸을 받는다
 * @details 변이: 주인을 보지 않고 받아 주면 빈 칸 스택에 같은 번호가 둘 올라 다음 두 할당이 한 칸을 받는다(마지막 단언이 진다).
 */
SW_TEST_CASE( ComponentDataPoolTest, IgnoresDoubleFree )
{
    PoolTestPool  pool;
    PoolTestOwner first{ 1 };
    PoolTestOwner second{ 2 };
    PoolTestPage* pPage = nullptr;
    const uint32  slot  = pool.allocateSlot( &first, pPage );
    pool.freeSlot( slot );
    {
        test::ScopedAssertCapture capture;
        pool.freeSlot( slot );
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    SW_EXPECT_EQUAL( 0u, pool.getLiveSlotCount() );
    const uint32 reused = pool.allocateSlot( &first, pPage );
    const uint32 fresh  = pool.allocateSlot( &second, pPage );
    SW_EXPECT_EQUAL( slot, reused );
    SW_EXPECT_TRUE( fresh != reused );
    SW_EXPECT_EQUAL( 2u, pool.getLiveSlotCount() );
}

/**
 * @brief [ComponentDataPoolTest] 놓은 순서와 무관하게 번호가 가장 낮은 빈 칸부터 내준다(페이지를 건너서도)
 * @details 변이: LIFO 면 마지막에 놓은 칸(1)부터 돌아와 첫 단언이 진다.
 */
SW_TEST_CASE( ComponentDataPoolTest, HandsOutTheLowestFreeSlot )
{
    PoolTestPool  pool;
    PoolTestOwner owner{ 1 };
    PoolTestPage* pPage = nullptr;
    for ( uint32 index = 0; index < 10; ++index )
    {
        SW_EXPECT_EQUAL( index, pool.allocateSlot( &owner, pPage ) );
    }
    pool.freeSlot( 6 );
    pool.freeSlot( 9 );
    pool.freeSlot( 1 );
    pool.freeSlot( 4 );

    SW_EXPECT_EQUAL( 1u, pool.allocateSlot( &owner, pPage ) );
    SW_EXPECT_EQUAL( 4u, pool.allocateSlot( &owner, pPage ) );
    SW_EXPECT_EQUAL( 6u, pool.allocateSlot( &owner, pPage ) );
    SW_EXPECT_EQUAL( 9u, pool.allocateSlot( &owner, pPage ) );
    SW_EXPECT_EQUAL( 10u, pool.allocateSlot( &owner, pPage ) );
}

/**
 * @brief [ComponentDataPoolTest] 새 페이지는 칸을 받은 쪽의 태그가 아니라 페이지의 `kMemoryTag` 로 잡힌다(페이지는 여러 컴포넌트가 함께 쓴다)
 * @details 변이: 저장소가 태그 구간을 열지 않으면 페이지가 부른 쪽(Game) 줄에 잡혀 두 단언이 모두 진다.
 */
SW_TEST_CASE( ComponentDataPoolTest, PagesUseThePageTagNotTheCallerTag )
{
    PoolTestPool  pool;
    PoolTestOwner owner{ 1 };
    PoolTestPage* pPage = nullptr;

    const ScopedMemoryTag callerScope{ MemoryTag::Game };
    const int64           pageBytes = Memory::getThreadLiveBytes( PoolTestPage::kMemoryTag );
    const int64           gameBytes = Memory::getThreadLiveBytes( MemoryTag::Game );
    const uint32          slot      = pool.allocateSlot( &owner, pPage ); // 첫 칸이 첫 페이지를 잡는다
    if constexpr ( kMemoryTagScopesEnabled )
    {
        SW_EXPECT_TRUE( Memory::getThreadLiveBytes( PoolTestPage::kMemoryTag ) - pageBytes >= static_cast<int64>( sizeof( PoolTestPage ) ) );
        SW_EXPECT_EQUAL( gameBytes, Memory::getThreadLiveBytes( MemoryTag::Game ) );
    }
    pool.freeSlot( slot );
}

SW_TEST_FILE_END()
