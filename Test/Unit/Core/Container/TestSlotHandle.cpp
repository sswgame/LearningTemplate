#include "pch.h"

#include "Core/Container/SlotHandle.h"
#include "Core/Container/SlotHandleTable.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSlotHandle )

using namespace sw;

// 두 잠금 정책이 함께 쓰는 칸 상태 규칙: 새 칸은 비어 있고 세대 1, 비우면 다음 세대의 빈 칸, 세대 끝에서 비우면 은퇴.
static_assert( internal::SlotState::isOccupied( internal::SlotState::kFirstGeneration ) == false );
static_assert( internal::SlotState::getGeneration( internal::SlotState::makeOccupied( 5u ) ) == 5u );
static_assert( internal::SlotState::isOccupied( internal::SlotState::makeOccupied( 5u ) ) );
static_assert( internal::SlotState::makeReleased( 5u ) == 6u );
static_assert( internal::SlotState::isRetiredOnRelease( internal::SlotState::kGenerationMask ) );
static_assert( internal::SlotState::isRetiredOnRelease( 5u ) == false );

SW_TEST_CASE( SlotHandleTest, PackedRoundTripAndInvalid )
{
    SlotHandle invalid;
    SW_EXPECT_FALSE( invalid.isValid() );
    SW_EXPECT_EQUAL( 0u, invalid.getPacked() );

    const SlotHandle handle = SlotHandle::make( 7u, 3u );
    SW_EXPECT_TRUE( handle.isValid() );
    SW_EXPECT_EQUAL( 7u, handle.index() );
    SW_EXPECT_EQUAL( 3u, handle.generation() );
    SW_EXPECT_EQUAL( handle, SlotHandle::fromPacked( handle.getPacked() ) );
    SW_EXPECT_NOT_EQUAL( handle, SlotHandle::make( 7u, 4u ) );
}

SW_TEST_CASE( SlotHandleTableTest, GenerationInvalidatesStaleHandles )
{
    SlotHandleTable<uint32> table;
    const SlotHandle        first = table.insert( 42u );
    SW_EXPECT_TRUE( first.isValid() );
    uint32* pSlot = table.find( first );
    SW_REQUIRE_NOT_NULL( pSlot );
    SW_EXPECT_EQUAL( 42u, *pSlot );

    uint32 taken{ 0 };
    SW_EXPECT_TRUE( table.take( first, taken ) );
    SW_EXPECT_EQUAL( 42u, taken );
    SW_EXPECT_TRUE( table.find( first ) == nullptr );

    const SlotHandle second = table.insert( 99u );
    SW_EXPECT_EQUAL( first.index(), second.index() );
    SW_EXPECT_NOT_EQUAL( first, second );
    SW_EXPECT_TRUE( table.find( first ) == nullptr );
    uint32* pReused = table.find( second );
    SW_REQUIRE_NOT_NULL( pReused );
    SW_EXPECT_EQUAL( 99u, *pReused );
}

SW_TEST_CASE( SlotHandleTableTest, MultiSlotAndFreeListRecycling )
{
    SlotHandleTable<int32> table;
    SlotHandle             h0 = table.insert( 100 );
    SlotHandle             h1 = table.insert( 200 );
    SlotHandle             h2 = table.insert( 300 );
    SlotHandle             h3 = table.insert( 400 );

    SW_EXPECT_EQUAL( 100, *table.find( h0 ) );
    SW_EXPECT_EQUAL( 200, *table.find( h1 ) );
    SW_EXPECT_EQUAL( 300, *table.find( h2 ) );
    SW_EXPECT_EQUAL( 400, *table.find( h3 ) );

    // h1(index 1)과 h3(index 3) 삭제
    table.erase( h1 );
    table.erase( h3 );

    SW_EXPECT_TRUE( table.find( h1 ) == nullptr );
    SW_EXPECT_TRUE( table.find( h3 ) == nullptr );
    SW_EXPECT_TRUE( table.find( h0 ) != nullptr );
    SW_EXPECT_TRUE( table.find( h2 ) != nullptr );

    // 새로운 아이템 삽입 (프리 리스트에서 재활용)
    SlotHandle hRecycle1 = table.insert( 500 );
    SlotHandle hRecycle2 = table.insert( 600 );

    // 재활용된 슬롯은 인덱스는 같으나 generation이 증가하여 고유함
    SW_EXPECT_TRUE( hRecycle1.index() == h3.index() || hRecycle1.index() == h1.index() );
    SW_EXPECT_TRUE( hRecycle2.index() == h3.index() || hRecycle2.index() == h1.index() );
    SW_EXPECT_TRUE( table.find( h1 ) == nullptr );
    SW_EXPECT_TRUE( table.find( h3 ) == nullptr );
    SW_EXPECT_EQUAL( 500, *table.find( hRecycle1 ) );
    SW_EXPECT_EQUAL( 600, *table.find( hRecycle2 ) );
}

SW_TEST_CASE( SlotHandleTableTest, ForEachAndIteration )
{
    SlotHandleTable<int32> table;
    SlotHandle             h0 = table.insert( 10 );
    SlotHandle             h1 = table.insert( 20 );
    SlotHandle             h2 = table.insert( 30 );
    table.erase( h1 );

    // 1) forEach
    int32 sum{ 0 };
    table.forEach( [&sum]( int32 element )
    {
        sum += element;
    } );
    SW_EXPECT_EQUAL( 40, sum );

    // 2) forEachHandle (non-const)
    uint32 visitedCount{ 0 };
    table.forEachHandle( [&visitedCount]( SlotHandle handle, int32& element )
    {
        SW_EXPECT_TRUE( handle.isValid() );
        element += 1;
        ++visitedCount;
    } );
    SW_EXPECT_EQUAL( 2u, visitedCount );
    SW_EXPECT_EQUAL( 11, *table.find( h0 ) );
    SW_EXPECT_EQUAL( 31, *table.find( h2 ) );

    // 3) forEachHandle (const)
    const SlotHandleTable<int32>& constTable = table;
    int32                         constSum{ 0 };
    constTable.forEachHandle( [&constSum]( SlotHandle handle, const int32& element )
    {
        SW_EXPECT_TRUE( handle.isValid() );
        constSum += element;
    } );
    SW_EXPECT_EQUAL( 42, constSum );
}

SW_TEST_CASE( SlotHandleTableTest, ClearAndInvalidHandleSafety )
{
    SlotHandleTable<int32> table;
    SlotHandle             h0 = table.insert( 10 );
    SlotHandle             h1 = table.insert( 20 );

    // 1) 무효 핸들 접근
    SlotHandle invalidHandle{};
    SW_EXPECT_TRUE( table.find( invalidHandle ) == nullptr );
    int32 takenValue{ 0 };
    SW_EXPECT_FALSE( table.take( invalidHandle, takenValue ) );

    // 2) 범위 밖의 인덱스 핸들
    SlotHandle outOfRange = SlotHandle::make( 9999u, 1u );
    SW_EXPECT_TRUE( table.find( outOfRange ) == nullptr );

    // 3) clear
    table.clear();
    SW_EXPECT_TRUE( table.find( h0 ) == nullptr );
    SW_EXPECT_TRUE( table.find( h1 ) == nullptr );
}

SW_TEST_CASE( SlotHandleTableTest, StressGenerationRolloverAndRandomChurn )
{
    SlotHandleTable<int32> table;
    constexpr size_t       kCount = 500;
    vector<SlotHandle>     listHandle;
    listHandle.reserve( kCount );

    // 1) 500개 연속 할당
    for ( size_t index = 0; index < kCount; ++index )
    {
        listHandle.push_back( table.insert( static_cast<int32>( index * 10 ) ) );
    }

    // 2) 짝수 인덱스 250개 해제 (징검다리 해제)
    for ( size_t index = 0; index < kCount; index += 2 )
    {
        table.erase( listHandle[index] );
        SW_EXPECT_TRUE( table.find( listHandle[index] ) == nullptr );
    }

    // 홀수 인덱스는 여전히 유효해야 함
    for ( size_t index = 1; index < kCount; index += 2 )
    {
        int32* pElement = table.find( listHandle[index] );
        SW_REQUIRE_NOT_NULL( pElement );
        SW_EXPECT_EQUAL( static_cast<int32>( index * 10 ), *pElement );
    }

    // 3) 250개 신규 재할당 (프리리스트 재사용 및 Generation 증가 검증)
    vector<SlotHandle> listReusedHandle;
    listReusedHandle.reserve( kCount / 2 );
    for ( size_t index = 0; index < kCount / 2; ++index )
    {
        listReusedHandle.push_back( table.insert( static_cast<int32>( 10000 + index ) ) );
    }

    // 이전 짝수 핸들은 여전히 nullptr이어야 함 (stale handle 무효화)
    for ( size_t index = 0; index < kCount; index += 2 )
    {
        SW_EXPECT_TRUE( table.find( listHandle[index] ) == nullptr );
    }

    // 신규 할당된 핸들은 정상 조회되어야 함
    for ( size_t index = 0; index < kCount / 2; ++index )
    {
        int32* pElement = table.find( listReusedHandle[index] );
        SW_REQUIRE_NOT_NULL( pElement );
        SW_EXPECT_EQUAL( static_cast<int32>( 10000 + index ), *pElement );
    }
}

/**
 * @brief [SlotHandleTableTest] 세대는 점유 비트와 절대 섞이지 않는다
 * @details 슬롯의 "점유 중인가" 와 "몇 번째 세대인가" 는 한 원자값에 같이 산다 — 따로 두면 락
 *          없이 읽는 `get()` 이 둘을 두 번에 나눠 읽게 되고, 그 사이에 `erase()` 가 끼면
 *          "점유 중 + 옛 세대" 라는 있어서는 안 되는 조합이 보여 비워지는 중인 값의 주소가
 *          돌아간다. 합치는 대가로 세대가 31비트가 되었으므로, 최상위 비트를 켠 세대를 들고 온
 *          핸들이 점유 비트를 세대로 오해받아 통과하지 않는지를 여기서 못박는다.
 */
SW_TEST_CASE( SlotHandleTableTest, CraftedGenerationDoesNotAliasTheOccupiedBit )
{
    SlotHandleTable<int32> table;
    const SlotHandle       handle = table.insert( 77 );
    SW_REQUIRE_TRUE( handle.isValid() );
    SW_REQUIRE_NOT_NULL( table.find( handle ) );

    // 슬롯의 상태 워드에서 점유 비트가 켜지는 자리(최상위)를 세대에 얹은 핸들.
    const SlotHandle craftedHigh = SlotHandle::make( handle.index(), handle.generation() | 0x80000000u );
    SW_EXPECT_TRUE_MSG( table.find( craftedHigh ) == nullptr,
                        "최상위 비트를 켠 세대가 점유 비트와 겹쳐 통과했습니다" );

    // 최상위 비트만 켠 것도 마찬가지다.
    const SlotHandle craftedOnlyBit = SlotHandle::make( handle.index(), 0x80000000u );
    SW_EXPECT_TRUE( table.find( craftedOnlyBit ) == nullptr );

    // 진짜 핸들은 그대로 읽힌다.
    int32* pValue = table.find( handle );
    SW_REQUIRE_NOT_NULL( pValue );
    SW_EXPECT_EQUAL( 77, *pValue );

    // 지운 뒤 재사용된 슬롯에도 같은 규칙이 선다.
    table.erase( handle );
    const SlotHandle reused = table.insert( 88 );
    SW_REQUIRE_EQUAL( handle.index(), reused.index() );
    SW_EXPECT_TRUE( reused.generation() != handle.generation() );
    SW_EXPECT_TRUE( ( reused.generation() & 0x80000000u ) == 0 );
    SW_EXPECT_TRUE( table.find( handle ) == nullptr );
    SW_EXPECT_TRUE( table.find( SlotHandle::make( reused.index(), reused.generation() | 0x80000000u ) ) == nullptr );
    SW_REQUIRE_NOT_NULL( table.find( reused ) );
    SW_EXPECT_EQUAL( 88, *table.find( reused ) );
}

/**
 * @brief [SlotHandleTableTest] `clear` 뒤에 새로 넣은 값을 비우기 전의 핸들로 꺼낼 수 없다.
 * @details `clear` 가 슬롯을 버리고 세대를 1 부터 다시 시작하면 비우기 전의 `(0, 1)` 핸들이 새 값으로 풀린다.
 */
SW_TEST_CASE( SlotHandleTableTest, ClearKeepsOldHandlesInvalid )
{
    sw::SlotHandleTable<int32> table;
    const sw::SlotHandle       oldHandle = table.insert( 100 );
    SW_REQUIRE_NOT_NULL( table.find( oldHandle ) );

    table.clear();
    SW_EXPECT_TRUE( table.empty() );
    SW_EXPECT_TRUE( table.find( oldHandle ) == nullptr );

    const sw::SlotHandle newHandle = table.insert( 200 );
    SW_REQUIRE_NOT_NULL( table.find( newHandle ) );
    SW_EXPECT_EQUAL( 200, *table.find( newHandle ) );
    SW_EXPECT_TRUE_MSG( table.find( oldHandle ) == nullptr, "비우기 전의 핸들이 새 값을 가리킵니다" );
}

/**
 * @brief [SlotHandleTableTest] 부르는 쪽이 지키는 표(`SlotTableSync::External`)도 같은 규칙이다 — 놓은 칸은 다시 쓰되 옛 핸들 · 비우기 전 핸들은 무효다.
 */
SW_TEST_CASE( SlotHandleTableTest, ExternalSyncFollowsTheSameRules )
{
    sw::SlotHandleTable<int32, sw::SlotTableSync::External> table;
    const sw::SlotHandle                                    first  = table.insert( 1 );
    const sw::SlotHandle                                    second = table.insert( 2 );
    SW_EXPECT_EQUAL( 2u, table.size() );
    SW_REQUIRE_NOT_NULL( table.find( second ) );
    SW_EXPECT_EQUAL( 2, *table.find( second ) );

    int32 taken = 0;
    SW_EXPECT_TRUE( table.take( first, taken ) );
    SW_EXPECT_EQUAL( 1, taken );
    SW_EXPECT_FALSE( table.take( first, taken ) ); // 이중 반납은 세대 검사가 막는다
    const sw::SlotHandle reused = table.insert( 3 );
    SW_EXPECT_EQUAL( first.index(), reused.index() );
    SW_EXPECT_TRUE( reused.generation() != first.generation() );
    SW_EXPECT_TRUE( table.find( first ) == nullptr );

    uint32 visited = 0;
    table.forEachHandle( [&]( sw::SlotHandle handle, int32& value )
    {
        ++visited;
        SW_EXPECT_TRUE( table.find( handle ) == &value );
    } );
    SW_EXPECT_EQUAL( 2u, visited );

    table.clear();
    SW_EXPECT_TRUE( table.empty() );
    const sw::SlotHandle fresh = table.insert( 4 );
    SW_EXPECT_TRUE( table.find( reused ) == nullptr && table.find( second ) == nullptr ); // 비우기 전 핸들은 새 값을 가리키지 않는다
    SW_REQUIRE_NOT_NULL( table.find( fresh ) );
    SW_EXPECT_EQUAL( 4, *table.find( fresh ) );
    SW_EXPECT_EQUAL( 1u, sw::SlotHandle::nextGeneration( 0x7FFF'FFFFu, 0x7FFF'FFFFu ) ); // 한 바퀴 돌면 0 을 건너뛴다
}

namespace
{
    /** @brief 지연 재사용 정책의 가짜 시계입니다(테스트가 키와 워터마크를 손으로 올린다). */
    struct TestReuseClock
    {
        uint64 _reuseKey{ 1 };
        uint64 _reuseWatermark{ 0 };

        uint64 getReuseKey() const { return _reuseKey; }
        uint64 getReuseWatermark() const { return _reuseWatermark; }
    };
} // namespace

/**
 * @brief [SlotHandleTableTest] 지연 재사용 표는 놓은 칸을 워터마크가 놓을 때의 키에 닿기 전에는 다시 쓰지 않고, 닿으면 다시 쓴다. 세워 둔 칸은 크기에 들지 않는다.
 * @details 변이: `freeSlot` 이 지연 재사용에서도 곧바로 빈 칸 목록에 넣으면 첫 단언이, `insert` 가 세워 둔 칸을 풀지 않으면 셋째 단언이 진다.
 */
SW_TEST_CASE( SlotHandleTableTest, DeferredReuseWaitsForTheWatermark )
{
    TestReuseClock                                                           clock;
    sw::SlotHandleTable<uint32, sw::SlotTableSync::Internal, TestReuseClock> table{ clock };
    const sw::SlotHandle                                                     first = table.insert( 7u );
    uint32                                                                   taken = 0;
    SW_EXPECT_TRUE( table.take( first, taken ) );
    SW_EXPECT_EQUAL( 7u, taken );
    SW_EXPECT_EQUAL( 0u, table.size() );

    const sw::SlotHandle beforeWatermark = table.insert( 8u );
    SW_EXPECT_NOT_EQUAL( first.index(), beforeWatermark.index() );
    SW_EXPECT_TRUE( table.find( first ) == nullptr );

    clock._reuseWatermark               = 1;
    const sw::SlotHandle afterWatermark = table.insert( 9u );
    SW_EXPECT_EQUAL( first.index(), afterWatermark.index() );
    SW_EXPECT_TRUE( table.find( first ) == nullptr );
    SW_EXPECT_EQUAL( 2u, table.size() );
}

/**
 * @brief [SlotHandleTest] 한 바퀴 도는 세대를 알아본다 — 핸들 표는 그 칸을 빈 칸 목록에 돌려놓지 않는다(돌린 칸을 다시 쓰면 한 바퀴 전 핸들이 새 값을 가리킨다)
 * @details 표 안에서 2^31 번 넣고 빼는 것은 단위 테스트로 너무 길어, 표가 쓰는 판정만 경계에서 본다.
 */
SW_TEST_CASE( SlotHandleTest, LastGenerationIsRecognizedAtTheMaskBoundary )
{
    SW_EXPECT_TRUE( sw::SlotHandle::isLastGeneration( 0x7FFF'FFFFu, 0x7FFF'FFFFu ) );
    SW_EXPECT_FALSE( sw::SlotHandle::isLastGeneration( 0x7FFF'FFFEu, 0x7FFF'FFFFu ) );
    SW_EXPECT_FALSE( sw::SlotHandle::isLastGeneration( 1u, 0x7FFF'FFFFu ) );
    SW_EXPECT_TRUE( sw::SlotHandle::isLastGeneration( 0xFFFF'FFFFu ) );
}

namespace
{
    /** @brief 키 표 테스트의 값입니다. 키를 스스로 든다(게임 오브젝트의 id 자리). */
    struct TestKeyedValue
    {
        uint64 _key{ 0 };
    };

    /** @brief 칸 8 개(4 × 2)의 키 정책입니다. 8 만큼 떨어진 키가 같은 칸을 고른다. */
    struct TestKeyPolicy
    {
        static constexpr uint32 kChunkSize = 4;
        static constexpr uint32 kMaxChunk  = 2;
        static uint64           getKey( const TestKeyedValue& value ) { return value._key; }
    };

    using TestKeyedTable = sw::SlotHandleTable<TestKeyedValue*, sw::SlotTableSync::External, void, sw::SlotKeyedBy<TestKeyPolicy>>;
} // namespace

/**
 * @brief [SlotHandleTableTest] 키 표는 키의 아래 비트로 칸을 고르고, 같은 칸의 다른 키는 칸에서 찾지 않는다.
 * @details 변이: 감긴 키가 들어온 뒤에도 값의 키를 견주지 않으면 마지막 단언(옛 키 3 이 새 키 11 의 값으로 풀린다)이 진다.
 */
SW_TEST_CASE( SlotHandleTableTest, KeyedTablePicksTheSlotByTheKeyLowBits )
{
    static_assert( TestKeyedTable::kSlotCount == 8, "TestKeyPolicy covers eight slots" );
    TestKeyedTable table;
    TestKeyedValue first{ 3 };
    table.insert( 3, &first );
    SW_EXPECT_TRUE( table.findInSlot( 3 ) == &first );
    SW_EXPECT_TRUE( table.find( 3 ) == &first );
    SW_EXPECT_TRUE( table.findInSlot( 11 ) == nullptr ); // 같은 칸(3)이지만 다른 키다
    SW_EXPECT_TRUE( table.find( 4 ) == nullptr );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );

    table.erase( 3, &first );
    SW_EXPECT_TRUE( table.find( 3 ) == nullptr );

    TestKeyedValue wrapped{ 11 };
    table.insert( 11, &wrapped );
    SW_EXPECT_TRUE( table.findInSlot( 11 ) == &wrapped );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
    SW_EXPECT_TRUE_MSG( table.findInSlot( 3 ) == nullptr, "감긴 키가 든 칸을 옛 키로 찾았습니다" );
}

/**
 * @brief [SlotHandleTableTest] 칸을 다른 살아 있는 값이 쓰면 나중 값은 넘침 맵에 들고, 잠금 없는 찾기는 맵을 보지 않는다. 비우기는 칸과 맵을 함께 비운다.
 * @details 변이: `insert` 가 막힌 칸을 덮어쓰면 첫 값이 사라져 둘째 단언이, `erase` 가 넘침 수를 고치지 않으면 넘침 수 단언이 진다.
 */
SW_TEST_CASE( SlotHandleTableTest, KeyedTableOverflowsWhenTheSlotIsTaken )
{
    TestKeyedTable table;
    TestKeyedValue first{ 2 };
    TestKeyedValue later{ 10 };
    table.insert( 2, &first );
    table.insert( 10, &later ); // 칸 2 는 first 가 쓰고 있다
    SW_EXPECT_EQUAL( 1u, table.getOverflowCount() );
    SW_EXPECT_TRUE( table.findInSlot( 2 ) == &first );
    SW_EXPECT_TRUE( table.findInSlot( 10 ) == nullptr );
    SW_EXPECT_TRUE( table.find( 10 ) == &later );

    table.insert( 2, &first ); // 같은 값을 다시 넣으면 칸에 그대로 둔다
    SW_EXPECT_EQUAL( 1u, table.getOverflowCount() );

    table.erase( 10, &later );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
    SW_EXPECT_TRUE( table.find( 10 ) == nullptr );
    SW_EXPECT_TRUE( table.find( 2 ) == &first );

    table.insert( 10, &later );
    table.clear();
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
    SW_EXPECT_TRUE( table.find( 2 ) == nullptr && table.find( 10 ) == nullptr );
    table.insert( 10, &later ); // 비운 뒤에는 칸이 비어 칸에 든다
    SW_EXPECT_TRUE( table.findInSlot( 10 ) == &later );
    SW_EXPECT_EQUAL( 0u, table.getOverflowCount() );
}

SW_TEST_FILE_END()
