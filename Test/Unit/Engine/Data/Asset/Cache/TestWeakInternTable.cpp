#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Data/Asset/Cache/WeakInternTable.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct WeakInternTableTestAccess @brief `WeakInternTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct WeakInternTableTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) countSlots( Object& self, Args&&... args )
        {
            return self.countSlots( std::forward<Args>( args )... );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestWeakInternTable )
using namespace sw;

// WeakInternTableTest — 키 → 약한 참조 표(공유 에셋 표 · 코드로 짓는 값 표가 쓴다): 놓인 값은 삭제자가 자기 칸을 지워 만료 칸이 쌓이지 않고,
// 넣기는 표를 훑지 않는다(예전에는 넣을 때마다 표 전체를 돌아 N 개 넣기가 N² 이었다). 떼어 낸 뒤 같은 키로 든 새 값은 옛 값이 사라져도 지워지지 않는다.

namespace
{
    struct FakeValue
    {
        int32 _id{ 0 };
    };

    using FakeTable = sw::WeakInternTable<int32, FakeValue>;

    /** @brief 소멸자에서 같은 표의 다른 값을 놓는 값입니다(칸 주인이 잠금을 푼 뒤 값을 지우는지 본다). */
    struct ChainValue
    {
        sw::shared_ptr<ChainValue> _pNext;
    };
} // namespace

/**
 * @brief [WeakInternTableTest] 5 만 키를 넣어도 넣기가 표를 훑지 않는다 — 쥔 채 넣고, 놓으면 칸이 모두 사라진다
 * @details 예전 구현은 넣을 때마다 표 전체를 돌아 5 만 키에 12 억 번 비교했다(초 단위). 시간 상한은 느린 디버그 빌드도 넉넉히 넘는 값이다.
 */
SW_TEST_CASE( WeakInternTableTest, InsertIsNotQuadratic )
{
    constexpr int32                       kKeyCount = 50'000;
    FakeTable                             table{ sw::MemoryTag::Asset };
    sw::vector<sw::shared_ptr<FakeValue>> listHeld;
    listHeld.reserve( kKeyCount );

    const sw::Stopwatch watch;
    for ( int32 key = 0; key < kKeyCount; ++key )
    {
        listHeld.push_back( table.insertOrGetLive( key, sw::make_shared<FakeValue>( FakeValue{ key } ) ) );
    }
    SW_EXPECT_TRUE( watch.getElapsed().toMilliseconds() < 2'000 );

    SW_EXPECT_EQUAL( size_t( kKeyCount ), table.countLive() );
    SW_EXPECT_EQUAL( size_t( kKeyCount ), sw::WeakInternTableTestAccess::countSlots( table ) );
    listHeld.clear();
    SW_EXPECT_EQUAL( size_t( 0 ), sw::WeakInternTableTestAccess::countSlots( table ) ); // 놓인 값이 자기 칸을 지웠다 — 걷을 만료 칸이 없다
}

/**
 * @brief [WeakInternTableTest] 키가 계속 바뀌는 쪽(크기를 끌어 바꾸는 편집)이 칸을 쌓지 않는다
 */
SW_TEST_CASE( WeakInternTableTest, ChurningKeysLeaveNoSlots )
{
    FakeTable table{ sw::MemoryTag::Asset };
    for ( int32 key = 0; key < 1'000; ++key )
    {
        const sw::shared_ptr<FakeValue> pValue = table.getOrCreate( key, []( int32 k )
        { return sw::make_shared<FakeValue>( FakeValue{ k } ); } );
        SW_REQUIRE_TRUE( pValue != nullptr );
        SW_EXPECT_EQUAL( key, pValue->_id );
        SW_EXPECT_EQUAL( size_t( 1 ), sw::WeakInternTableTestAccess::countSlots( table ) );
    }
    SW_EXPECT_EQUAL( size_t( 0 ), sw::WeakInternTableTestAccess::countSlots( table ) );
}

/**
 * @brief [WeakInternTableTest] 같은 키는 같은 객체이고, 늦게 넣은 쪽은 먼저 든 것을 받는다
 */
SW_TEST_CASE( WeakInternTableTest, SharesWhileHeld )
{
    FakeTable                       table{ sw::MemoryTag::Asset };
    const sw::shared_ptr<FakeValue> first  = table.insertOrGetLive( 7, sw::make_shared<FakeValue>( FakeValue{ 1 } ) );
    const sw::shared_ptr<FakeValue> second = table.insertOrGetLive( 7, sw::make_shared<FakeValue>( FakeValue{ 2 } ) );
    SW_EXPECT_TRUE( first.get() == second.get() );
    SW_EXPECT_EQUAL( 1, second->_id );
    SW_EXPECT_TRUE( table.findLive( 7 ).get() == first.get() );
}

/**
 * @brief [WeakInternTableTest] 떼어 낸 뒤 같은 키로 든 새 값은 옛 값을 놓아도 표에 남는다
 */
SW_TEST_CASE( WeakInternTableTest, DetachedOldValueKeepsNewSlot )
{
    FakeTable                 table{ sw::MemoryTag::Asset };
    sw::shared_ptr<FakeValue> pOld = table.insertOrGetLive( 3, sw::make_shared<FakeValue>( FakeValue{ 1 } ) );
    table.erase( 3 );
    const sw::shared_ptr<FakeValue> pNew = table.insertOrGetLive( 3, sw::make_shared<FakeValue>( FakeValue{ 2 } ) );
    SW_EXPECT_TRUE( pOld.get() != pNew.get() );
    pOld.reset();
    SW_EXPECT_TRUE( table.findLive( 3 ).get() == pNew.get() );
    SW_EXPECT_EQUAL( size_t( 1 ), sw::WeakInternTableTestAccess::countSlots( table ) );
}

/**
 * @brief [WeakInternTableTest] 표가 먼저 사라져도 값을 놓을 수 있고, 값의 소멸자가 같은 표의 값을 놓아도 잠금이 겹치지 않는다
 */
SW_TEST_CASE( WeakInternTableTest, ReleaseOutlivesTableAndNests )
{
    sw::shared_ptr<FakeValue> pSurvivor;
    {
        FakeTable table{ sw::MemoryTag::Asset };
        pSurvivor = table.insertOrGetLive( 1, sw::make_shared<FakeValue>( FakeValue{ 9 } ) );
    }
    SW_EXPECT_EQUAL( 9, pSurvivor->_id );
    pSurvivor.reset();

    sw::WeakInternTable<int32, ChainValue> chainTable{ sw::MemoryTag::Asset };
    sw::shared_ptr<ChainValue>             pHead = chainTable.insertOrGetLive( 1, sw::make_shared<ChainValue>() );
    pHead->_pNext                                = chainTable.insertOrGetLive( 2, sw::make_shared<ChainValue>() );
    SW_EXPECT_EQUAL( size_t( 2 ), sw::WeakInternTableTestAccess::countSlots( chainTable ) );
    pHead.reset(); // 1 의 칸 주인이 잠금을 푼 뒤 값을 지우고, 그 값이 2 를 놓는다
    SW_EXPECT_EQUAL( size_t( 0 ), sw::WeakInternTableTestAccess::countSlots( chainTable ) );
}

/**
 * @brief [WeakInternTableTest] 살아 있는 값마다 한 번 부르고, 쥔 쪽 수에서 순회의 사본은 뺀다 — 놓인 값은 부르지 않는다
 * @details 메모리 스냅숏(`AssetCacheBase::collectMemoryEntries`)의 참조 수가 이 값이다. 함수는 잠금 밖이라 그 안에서 표를 다시 찾아도 교착하지 않는다.
 */
SW_TEST_CASE( WeakInternTableTest, ForEachLiveVisitsHeldValuesOnce )
{
    FakeTable                 table{ sw::MemoryTag::Asset };
    sw::shared_ptr<FakeValue> pFirst       = table.insertOrGetLive( 1, sw::make_shared<FakeValue>( FakeValue{ 1 } ) );
    sw::shared_ptr<FakeValue> pFirstShared = pFirst;
    sw::shared_ptr<FakeValue> pSecond      = table.insertOrGetLive( 2, sw::make_shared<FakeValue>( FakeValue{ 2 } ) );
    sw::shared_ptr<FakeValue> pDropped     = table.insertOrGetLive( 3, sw::make_shared<FakeValue>( FakeValue{ 3 } ) );
    pDropped.reset();

    uint32 visitCount{ 0 };
    uint32 firstReferences{ 0 };
    uint32 secondReferences{ 0 };
    table.forEachLive( [&]( const int32& key, const FakeValue& value, uint32 referenceCount )
    {
        ++visitCount;
        SW_EXPECT_EQUAL( key, value._id );
        SW_EXPECT_TRUE( table.findLive( key ) != nullptr ); // 잠금 밖에서 부른다
        if ( key == 1 )
            firstReferences = referenceCount;
        if ( key == 2 )
            secondReferences = referenceCount;
    } );
    SW_EXPECT_EQUAL( 2u, visitCount );
    SW_EXPECT_EQUAL( 2u, firstReferences );
    SW_EXPECT_EQUAL( 1u, secondReferences );
}

SW_TEST_FILE_END()
