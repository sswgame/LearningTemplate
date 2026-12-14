#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Graphics/RHI/Backend/RHIRetireList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRHIRetireList )

using namespace sw;

/**
 * @brief [RHIRetireListTest] 키가 기준값 이하인 항목만 넣은 순서대로 꺼내고, 남는 항목의 순서도 지킨다
 */
SW_TEST_CASE( RHIRetireListTest, ExtractReadyKeepsInsertionOrder )
{
    RHIRetireList<int32> list;
    list.push( 1, 5 );
    list.push( 2, 3 );
    list.push( 3, 7 );
    list.push( 4, 3 );
    SW_EXPECT_EQUAL( size_t( 2 ), list.countReady( 3 ) );

    vector<int32> listReady;
    list.extractReady( 3, listReady );
    SW_REQUIRE_EQUAL( size_t( 2 ), listReady.size() );
    SW_EXPECT_EQUAL( 2, listReady[0] );
    SW_EXPECT_EQUAL( 4, listReady[1] );
    SW_EXPECT_EQUAL( size_t( 2 ), list.size() );

    // 기준값이 닿지 않으면 아무것도 꺼내지 않는다.
    list.extractReady( 4, listReady );
    SW_EXPECT_EQUAL( size_t( 2 ), listReady.size() );

    // 경계(키 == 기준값)는 꺼낸다. 꺼낸 것은 기존 그릇 뒤에 붙는다.
    list.extractReady( 7, listReady );
    SW_REQUIRE_EQUAL( size_t( 4 ), listReady.size() );
    SW_EXPECT_EQUAL( 1, listReady[2] );
    SW_EXPECT_EQUAL( 3, listReady[3] );
    SW_EXPECT_TRUE( list.isEmpty() );
}

namespace
{
    /** @brief 잠금을 놓을 때마다 두 목록의 꺼낼 수 있는 항목을 본다 — 첫째만 꺼내고 둘째가 남은 채로 놓으면 다른 스레드가 둘째만 먼저 꺼낼 수 있는 틈이다. */
    struct RecordingRetireLock
    {
        RHIRetireList<int32>* _pFirst{ nullptr };
        RHIRetireList<int32>* _pSecond{ nullptr };
        uint64                _threshold{ 0 };
        uint32                _unlockCount{ 0 };
        bool                  _bSplitSeen{ false };

        void lock() {}
        void unlock()
        {
            ++_unlockCount;
            _bSplitSeen = _bSplitSeen || ( _pFirst->countReady( _threshold ) == 0 && _pSecond->countReady( _threshold ) != 0 );
        }
    };
} // namespace

/**
 * @brief [RHIRetireListTest] 두 목록을 함께 꺼내면 용량을 늘리느라 잠금을 놓는 동안에도 첫째만 꺼낸 상태가 없다
 * @details `RHIReleaseQueue::releaseCompleted` 의 "통지 → 해제" 순서가 이 성질에 기댄다. 변이: 목록마다 `extractReadyReserving` 을 부르게 되돌리면 `_bSplitSeen` 이 참이 되어 진다.
 */
SW_TEST_CASE( RHIRetireListTest, ExtractTogetherNeverUnlocksBetweenLists )
{
    RHIRetireList<int32> first;
    RHIRetireList<int32> second;
    first.push( 1, 2 );
    second.push( 10, 2 );
    second.push( 11, 2 );

    RecordingRetireLock             recordingLock{ &first, &second, 2 };
    UniqueLock<RecordingRetireLock> lock{ recordingLock };
    vector<int32>                   listFirst;
    vector<int32>                   listSecond;
    first.extractReadyTogetherReserving( lock, 2, listFirst, second, listSecond );

    SW_EXPECT_TRUE( recordingLock._unlockCount != 0 ); // 빈 그릇이라 한 번은 놓고 늘렸다
    SW_EXPECT_FALSE( recordingLock._bSplitSeen );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFirst.size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), listSecond.size() );
    SW_EXPECT_EQUAL( 10, listSecond[0] );
    SW_EXPECT_TRUE( first.isEmpty() && second.isEmpty() );
}

/**
 * @brief [RHIRetireListTest] swap 으로 통째로 넘겨받은 뒤 extractAll 은 키와 상관없이 넣은 순서대로 모두 꺼낸다
 */
SW_TEST_CASE( RHIRetireListTest, SwapThenExtractAllTakesEverything )
{
    RHIRetireList<int32> list;
    list.push( 10, 100 );
    list.push( 20, 1 );

    RHIRetireList<int32> taken;
    taken.swap( list );
    SW_EXPECT_TRUE( list.isEmpty() );
    SW_EXPECT_EQUAL( size_t( 2 ), taken.size() );

    vector<int32> listAll;
    taken.extractAll( listAll );
    SW_REQUIRE_EQUAL( size_t( 2 ), listAll.size() );
    SW_EXPECT_EQUAL( 10, listAll[0] );
    SW_EXPECT_EQUAL( 20, listAll[1] );
    SW_EXPECT_TRUE( taken.isEmpty() );
}

SW_TEST_FILE_END()
