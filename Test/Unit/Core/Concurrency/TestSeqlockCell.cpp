// SeqlockCell — 단일 쓰기(번호 · 쓰는 스레드 검사), 여러 쓰기(기다리지 않는 시도 쓰기 · 섞인 값 없음), 바깥 잠금 쓰기.
#include "pch.h"

#include "Core/Concurrency/SeqlockCell.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Container/vector.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestSeqlockCell )

using namespace sw;

namespace
{
    struct SeqlockCellTestInternal
    {
        static constexpr uint32 kThreadCount = 4;
        static constexpr uint32 kWriteCount  = 20000;

        /** @brief 두 칸이 서로 맞는지로 섞인 값을 알아보는 값입니다(낱말 셋 — 칸 여럿에 걸친다). */
        struct CheckedValue
        {
            uint64 _value{ 0 };
            uint64 _inverse{ ~0ull };
            uint64 _copy{ 0 };

            bool isWhole() const { return _inverse == ~_value && _copy == _value; }
        };
    };
} // namespace

/** @brief [SeqlockCellTest] (단일 쓰기) 쓴 적 없으면 읽지 못하고, 쓴 값을 읽고, 되돌리면 다시 비어 있다 */
SW_TEST_CASE( SeqlockCellTest, SingleWriterReadsTheLastWrite )
{
    SeqlockCell<uint64, SeqlockWriters::Single> cell;
    uint64                                      value = 7;
    SW_EXPECT_FALSE( cell.tryRead( value ) );
    SW_EXPECT_EQUAL( uint64( 7 ), value ); // 읽지 못하면 받는 쪽을 건드리지 않는다

    cell.write( 10 );
    cell.write( 20 );
    SW_REQUIRE_TRUE( cell.tryRead( value ) );
    SW_EXPECT_EQUAL( uint64( 20 ), value );

    cell.reset();
    SW_EXPECT_FALSE( cell.tryRead( value ) );
}

/** @brief [SeqlockCellTest] (단일 쓰기) 번호를 받는 쓰기는 그 번호로 읽을 때만 내준다(링의 바퀴 확인) */
SW_TEST_CASE( SeqlockCellTest, SingleWriterReadBySequenceMatchesOnlyThatSequence )
{
    SeqlockCell<uint64, SeqlockWriters::Single> cell;
    cell.write( 100, 9 );
    uint64 value = 0;
    SW_EXPECT_FALSE( cell.tryRead( value, 1 ) ); // 앞 바퀴의 번호
    SW_REQUIRE_TRUE( cell.tryRead( value, 9 ) );
    SW_EXPECT_EQUAL( uint64( 100 ), value );
}

#if defined( SW_DO_CHECKS )
/** @brief [SeqlockCellTest] (단일 쓰기) 첫 쓰기와 다른 스레드가 쓰면 검사 구성은 단언한다 — "쓰는 스레드는 하나" 약속을 주석이 아니라 실행으로 막는다 */
SW_TEST_CASE( SeqlockCellTest, SingleWriterAssertsOnASecondWriterThread )
{
    SeqlockCell<uint64, SeqlockWriters::Single> cell;
    cell.write( 1 );
    {
        SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
        const test::ScopedAssertCapture capture;
        thread                     otherWriter( ThreadTestAccess::getKey(), "TestWorker", [&cell]()
        { cell.write( 2 ); } );
        otherWriter.join();
        SW_EXPECT_EQUAL( 1u, capture.getCount() );
    }
    cell.write( 3 ); // 첫 쓰기 스레드는 계속 쓴다
    uint64 value = 0;
    SW_REQUIRE_TRUE( cell.tryRead( value ) );
    SW_EXPECT_EQUAL( uint64( 3 ), value );
}
#endif

/** @brief [SeqlockCellTest] (여러 쓰기) 쓰기끼리 겹치면 진 쪽이 기다리지 않고 false 를 받고, 읽는 쪽은 섞인 값을 받지 않는다 */
SW_TEST_CASE( SeqlockCellTest, MultipleWritersNeverMixValues )
{
    using Internal = SeqlockCellTestInternal;
    SeqlockCell<Internal::CheckedValue, SeqlockWriters::Multiple> cell;
    atomic<uint32>                                                writerDoneCount{ 0 };
    atomic<uint32>                                                writtenCount{ 0 };
    vector<thread>                                           listThread;
    for ( uint32 threadIndex = 0; threadIndex < Internal::kThreadCount; ++threadIndex )
    {
        listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&cell, &writerDoneCount, &writtenCount, threadIndex]()
        {
            for ( uint32 writeIndex = 0; writeIndex < Internal::kWriteCount; ++writeIndex )
            {
                Internal::CheckedValue value;
                value._value   = ( static_cast<uint64>( threadIndex ) << 32 ) | writeIndex;
                value._inverse = ~value._value;
                value._copy    = value._value;
                if ( cell.tryWrite( value ) )
                    writtenCount.fetch_add( 1 );
            }
            writerDoneCount.fetch_add( 1 );
        } );
    }
    uint32 mixedCount = 0;
    while ( writerDoneCount.load() < Internal::kThreadCount )
    {
        Internal::CheckedValue value;
        if ( cell.tryRead( value ) && value.isWhole() == false )
            ++mixedCount;
    }
    for ( thread& worker : listThread )
    {
        worker.join();
    }
    SW_EXPECT_EQUAL( 0u, mixedCount );
    SW_EXPECT_TRUE( writtenCount.load() > 0 );

    Internal::CheckedValue last;
    SW_REQUIRE_TRUE( cell.tryRead( last ) ); // 쓰기가 다 끝난 뒤에는 마지막 값을 읽는다
    SW_EXPECT_TRUE( last.isWhole() );
}

/** @brief [SeqlockCellTest] (여러 쓰기) 바깥 잠금이 줄 세운 쓰기는 준 번호로 남는다(여러 쓰기 링의 칸) */
SW_TEST_CASE( SeqlockCellTest, MultipleWritersSerializedWriteKeepsTheGivenSequence )
{
    SeqlockCell<uint64, SeqlockWriters::Multiple> cell;
    cell.writeSerialized( 5, 3 );
    uint64 value = 0;
    SW_EXPECT_FALSE( cell.tryRead( value, 2 ) );
    SW_REQUIRE_TRUE( cell.tryRead( value, 3 ) );
    SW_EXPECT_EQUAL( uint64( 5 ), value );
    SW_EXPECT_TRUE( cell.tryWrite( 6 ) ); // 다툼이 없으면 시도 쓰기는 늘 쓴다
    SW_REQUIRE_TRUE( cell.tryRead( value, 4 ) );        // 앞 번호 + 1
    SW_EXPECT_EQUAL( uint64( 6 ), value );
}

/** @brief [SeqlockCellTest] 다시 읽기는 쓴 적 없는 칸에서 정해진 횟수 뒤 false 로 돌아오고 받는 쪽을 건드리지 않는다(쓰는 쪽이 멈춰도 기다림이 끝난다) */
SW_TEST_CASE( SeqlockCellTest, ReadRetryingGivesUpOnAnUnwrittenCell )
{
    SeqlockCell<uint64, SeqlockWriters::Multiple> cell;
    uint64                                        value = 7;
    SW_EXPECT_FALSE( cell.readRetrying( value ) );
    SW_EXPECT_EQUAL( uint64( 7 ), value );
    cell.writeRetrying( 8 );
    SW_REQUIRE_TRUE( cell.readRetrying( value ) );
    SW_EXPECT_EQUAL( uint64( 8 ), value );
}

/** @brief [SeqlockCellTest] 시작값을 준 칸은 쓰기 없이 읽히고(순번 1), 기다리는 읽기는 마지막 쓴 값을 준다 */
SW_TEST_CASE( SeqlockCellTest, InitialValueIsReadableAndReadWaitingGivesTheLastWrite )
{
    SeqlockCell<uint64, SeqlockWriters::Multiple> cell{ 5 };
    uint64                                        value = 0;
    SW_REQUIRE_TRUE( cell.tryRead( value, 1 ) );
    SW_EXPECT_EQUAL( uint64( 5 ), value );

    cell.writeRetrying( 9 );
    cell.readWaiting( value );
    SW_EXPECT_EQUAL( uint64( 9 ), value );
}

/**
 * @brief [SeqlockCellTest] (여러 쓰기) 기다리는 쓰기는 하나도 버려지지 않고, 다시 읽기는 섞인 값을 받지 않는다
 * @details 쓰기마다 순번이 하나 오르므로 다 끝난 뒤 순번이 쓰기 수와 같아야 한다. 변이: `writeRetrying` 이 겹친 쓰기를 버리면 그 순번으로 읽지 못한다.
 */
SW_TEST_CASE( SeqlockCellTest, MultipleWritersWriteRetryingKeepsEveryWrite )
{
    using Internal = SeqlockCellTestInternal;
    SeqlockCell<Internal::CheckedValue, SeqlockWriters::Multiple> cell;
    atomic<uint32>                                                writerDoneCount{ 0 };
    vector<thread>                                           listThread;
    for ( uint32 threadIndex = 0; threadIndex < Internal::kThreadCount; ++threadIndex )
    {
        listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&cell, &writerDoneCount, threadIndex]()
        {
            for ( uint32 writeIndex = 0; writeIndex < Internal::kWriteCount; ++writeIndex )
            {
                Internal::CheckedValue value;
                value._value   = ( static_cast<uint64>( threadIndex ) << 32 ) | writeIndex;
                value._inverse = ~value._value;
                value._copy    = value._value;
                cell.writeRetrying( value );
            }
            writerDoneCount.fetch_add( 1 );
        } );
    }
    uint32 mixedCount = 0;
    while ( writerDoneCount.load() < Internal::kThreadCount )
    {
        Internal::CheckedValue value;
        if ( cell.readRetrying( value ) && value.isWhole() == false )
            ++mixedCount;
    }
    for ( thread& worker : listThread )
    {
        worker.join();
    }
    SW_EXPECT_EQUAL( 0u, mixedCount );
    Internal::CheckedValue last;
    SW_EXPECT_TRUE( cell.tryRead( last, static_cast<uint64>( Internal::kThreadCount ) * Internal::kWriteCount ) );
}

SW_TEST_FILE_END()
