// RaceDetectContext — 읽기끼리 · 같은 스레드의 재진입(컨테이너의 가드 메서드가 가드 메서드를 부름)은 경합이 아니고, 주인이 나가면 다음 스레드가 조용히 들어오며, 복사본은 0 에서 시작하는지.
// 진짜 경합(다른 스레드가 동시에 들어옴)은 여기서 볼 수 없다 — 보고 뒤 디버거로 멈추기(`SW_DEBUG_BREAK`) 때문이다. 경합이 아니어야 할 꼴이 경합으로 잡히면 그 자리에서 멈춰 사례가 진다. 배포 구성은 추적이 없어 모두 그냥 지난다.
#include "pch.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/RaceDetectContext.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/deque.h"
#include "Core/Container/map.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

namespace sw
{
    /** @struct RaceDetectContextTestAccess @brief `RaceDetectContext` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RaceDetectContextTestAccess
    {
        static RaceDetectContext::ReportFunctionSuspension suspendReportFunction() { return RaceDetectContext::suspendReportFunction(); }
        static DataRaceReportFunction                      getReportFunction() { return RaceDetectContext::getReportFunction(); }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestRaceDetectContext )

using namespace sw;

/**
 * @brief 두 스레드가 같은 컨텍스트에 읽기로만 겹쳐 들어와도 경합이 아니다.
 */
SW_TEST_CASE( DataRaceDetectorTest, ConcurrentReadsAreNotARace )
{
    RaceDetectContext context;
    atomic<uint32>    finishedCount{ 0 };
    const auto        readMany = [&context, &finishedCount]()
    {
        for ( int32 iteration = 0; iteration < 1000; ++iteration )
        {
            const ScopedRaceRead read( context );
        }
        finishedCount.fetch_add( 1 );
    };
    thread first( ThreadTestAccess::getKey(), "TestWorker", readMany );
    thread second( ThreadTestAccess::getKey(), "TestWorker", readMany );
    first.join();
    second.join();
    SW_EXPECT_EQUAL( 2u, finishedCount.load() );
}

/**
 * @brief 같은 스레드의 재진입은 경합이 아니다 — `set::operator=( initializer_list )` 는 쓰기 가드를 잡고 `clear()` · `insert()` 를 부른다.
 * @details 검출기가 주인 스레드를 기억하지 않으면 Debug 에서 set · map 에 초기화 리스트를 대입하기만 해도 없는 경합이 뜬다(여기서 멈춘다).
 */
SW_TEST_CASE( DataRaceDetectorTest, SameThreadReentryIsNotARace )
{
    set<int32> uniqueValue;
    uniqueValue = { 5, 17, 42 };
    SW_EXPECT_EQUAL( size_t( 3 ), uniqueValue.size() );

    map<string, int32> mapScore;
    mapScore = {
        { string( "hp" ), 100 }
    };
    SW_EXPECT_EQUAL( size_t( 1 ), mapScore.size() );

    // 쓰기 가드 안에서 읽기 가드를 부르는 경로도 같은 이유로 안전해야 한다.
    mapScore[string( "mp" )] = 50;
    SW_EXPECT_EQUAL( size_t( 2 ), mapScore.size() );
}

/**
 * @brief 주인이 나가면(수가 0) 주인 자리를 비워 다음 스레드가 조용히 들어온다 — 옛 주인 id 가 남으면 검출기가 눈이 먼다.
 */
SW_TEST_CASE( DataRaceDetectorTest, OwnerIsReleasedSoAnotherThreadCanEnter )
{
    RaceDetectContext context;
    context.enterWrite();
    context.exitWrite();

    atomic<uint32> otherThreadDone{ 0 };
    thread         other( ThreadTestAccess::getKey(), "TestWorker", [&context, &otherThreadDone]()
            {
        context.enterWrite();
        context.exitWrite();
        context.enterRead();
        context.exitRead();
        otherThreadDone.store( 1 );
    } );
    other.join();
    SW_EXPECT_EQUAL( 1u, otherThreadDone.load() );

    // 다시 이 스레드가 들어갈 수 있다(주인 자리가 또 비워졌다).
    context.enterRead();
    context.exitRead();
}

/**
 * @brief 한 스레드가 쓰기 안에서 읽고, 읽기 안에서 쓰는 것은 재진입이다. 여러 스레드가 읽고 모두 나간 뒤에는 읽기 주인 자리가 비어 같은 꼴이 다시 통과한다.
 * @details 읽기 · 쓰기 주인을 한 칸에 두면 첫 읽기 스레드가 주인으로 남아, 다른 스레드가 함께 읽는 동안 쓰기로 들어와도 넘어갔다.
 */
SW_TEST_CASE( DataRaceDetectorTest, ReadWriteReentryOnSameThreadIsNotARace )
{
    RaceDetectContext context;
    context.enterWrite();
    context.enterRead();
    context.exitRead();
    context.exitWrite();

    context.enterRead();
    context.enterWrite();
    context.exitWrite();
    context.exitRead();

    atomic<uint32> finishedCount{ 0 };
    const auto     readMany = [&context, &finishedCount]()
    {
        for ( int32 iteration = 0; iteration < 1000; ++iteration )
        {
            const ScopedRaceRead read( context );
        }
        finishedCount.fetch_add( 1 );
    };
    thread first( ThreadTestAccess::getKey(), "TestWorker", readMany );
    thread second( ThreadTestAccess::getKey(), "TestWorker", readMany );
    first.join();
    second.join();
    SW_EXPECT_EQUAL( 2u, finishedCount.load() );

    context.enterRead();
    context.enterWrite();
    context.exitWrite();
    context.exitRead();
}

/**
 * @brief 컨텍스트를 복사하면 복사본은 0 에서 시작한다 — 원본이 쓰기 중이어도 다른 스레드가 복사본에 쓰기로 들어오면 경합이 아니다.
 */
SW_TEST_CASE( DataRaceDetectorTest, CopyStartsUnowned )
{
    RaceDetectContext original;
    original.enterWrite();
    RaceDetectContext copied = original;

    atomic<uint32> otherThreadDone{ 0 };
    thread         other( ThreadTestAccess::getKey(), "TestWorker", [&copied, &otherThreadDone]()
            {
        copied.enterWrite();
        copied.exitWrite();
        otherThreadDone.store( 1 );
    } );
    other.join();
    original.exitWrite();
    SW_EXPECT_EQUAL( 1u, otherThreadDone.load() );
}

namespace
{
    /** @brief 테스트용 보고 함수입니다(불리지 않는다 — 칸의 주인만 본다). */
    void ignoreDataRaceReportForTest( const utf8*, const void*, uint32, uint32 )
    {
    }
    /** @brief 둘째 보고 함수입니다. */
    void ignoreDataRaceReportForTestOther( const utf8*, const void*, uint32, uint32 )
    {
    }

    struct RaceDetectContextTestUtil
    {
        /** @brief 복사 중인 원소가 들어왔음과 놓아도 됨을 주고받는 두 칸입니다(std::latch 두 개와 같다). */
        struct CopyLatch
        {
            atomic<uint32> _entered{ 0 };
            atomic<uint32> _released{ 0 };
        };

        /** @brief 복사 생성자가 래치가 풀릴 때까지 멈추는 원소입니다. 컨테이너 대입이 원본의 읽기 가드를 쥔 채 이 안에 머문다. 이동은 멈추지 않는다. */
        struct BlockingCopy
        {
            CopyLatch* _pLatch;

            explicit BlockingCopy( CopyLatch* pLatch )
                : _pLatch{ pLatch }
            {
            }
            BlockingCopy( const BlockingCopy& other )
                : _pLatch{ other._pLatch }
            {
                _pLatch->_entered.store( 1, std::memory_order_release );
                Futex::wakeAll( _pLatch->_entered );
                while ( _pLatch->_released.load( std::memory_order_acquire ) == 0 )
                {
                    Futex::wait( _pLatch->_released, 0 );
                }
            }
            BlockingCopy( BlockingCopy&& ) noexcept            = default;
            BlockingCopy& operator=( const BlockingCopy& )     = default;
            BlockingCopy& operator=( BlockingCopy&& ) noexcept = default;
            ~BlockingCopy()                                    = default;
        };

        /**
         * @brief 다른 스레드가 `target = source` 로 @p source 의 읽기 가드를 쥔 동안 이 스레드에서 @p access 를 부릅니다.
         * @details 원소 복사가 래치에서 멈추므로 겹침은 시간이 아니라 사건으로 정해진다. @p access 가 쓰기 가드를 잡으면 경합 보고 뒤 멈춘다.
         */
        template <typename TContainer, typename FAccess>
        static void accessWhileOtherThreadCopies( TContainer& source, CopyLatch& latch, FAccess&& access )
        {
            TContainer target;
            thread     copyThread( ThreadTestAccess::getKey(), "TestWorker", [&target, &source]()
                    {
                target = source;
            } );
            while ( latch._entered.load( std::memory_order_acquire ) == 0 )
            {
                Futex::wait( latch._entered, 0 );
            }
            access();
            latch._released.store( 1, std::memory_order_release );
            Futex::wakeAll( latch._released );
            copyThread.join();
        }
    };
} // namespace

/**
 * @brief 원소를 내주는 조회(at · operator[] · front · back · data)는 const 판이 아니어도 읽기다 — 다른 스레드가 같은 컨테이너를 읽는 동안 불러도 경합이 아니다.
 * @details 표준은 이 조회를 레이스 판정에서 const 로 본다([container.requirements.dataraces]). 쓰기 가드였을 때는 작업 스레드가 공유 목록을
 *          `listNode[index]` 로 읽기만 해도 쓰기끼리 겹친 것으로 보고 멈췄다(TaskNodePool 동시 떼기 사례의 작업 스레드 크래시, 1fa3b42ebe).
 */
SW_TEST_CASE( DataRaceDetectorTest, ElementAccessWhileAnotherThreadReadsIsNotARace )
{
    using Util = RaceDetectContextTestUtil;
    {
        Util::CopyLatch            latch;
        vector<Util::BlockingCopy> listSource;
        listSource.reserve( 2 );
        listSource.emplace_back( &latch );
        listSource.emplace_back( &latch );
        const Util::BlockingCopy* pFirst = nullptr;
        const Util::BlockingCopy* pLast  = nullptr;
        Util::accessWhileOtherThreadCopies( listSource, latch, [&listSource, &pFirst, &pLast]()
        {
            pFirst = &listSource[0];
            SW_EXPECT_TRUE( &listSource.at( 1 ) == &listSource.back() );
            SW_EXPECT_TRUE( &listSource.front() == listSource.data() );
            pLast = &listSource.back();
        } );
        SW_EXPECT_TRUE( pFirst == listSource.data() );
        SW_EXPECT_TRUE( pLast == listSource.data() + 1 );
    }
    {
        Util::CopyLatch           latch;
        deque<Util::BlockingCopy> listSource;
        listSource.emplace_back( &latch );
        listSource.emplace_back( &latch );
        const Util::BlockingCopy* pFirst = nullptr;
        Util::accessWhileOtherThreadCopies( listSource, latch, [&listSource, &pFirst]()
        {
            pFirst = &listSource[0];
            SW_EXPECT_TRUE( &listSource.at( 1 ) == &listSource.back() );
            SW_EXPECT_TRUE( &listSource.front() == pFirst );
        } );
        SW_EXPECT_TRUE( pFirst == &listSource.front() );
    }
}

/**
 * @brief [DataRaceDetectorTest] 경합 보고 함수 칸은 하나다 — 엔진 보고기를 떼어 둔 범위에서 건 뒤 둘째 등록은 단언하고 덮지 않으며, 범위가 끝나면 엔진 보고기가 돌아온다
 */
SW_TEST_CASE( DataRaceDetectorTest, SecondReportFunctionBindAsserts )
{
    const sw::DataRaceReportFunction pHostReport = RaceDetectContextTestAccess::getReportFunction();
    {
        const sw::RaceDetectContext::ReportFunctionSuspension hostSuspension = RaceDetectContextTestAccess::suspendReportFunction();
        SW_EXPECT_TRUE( RaceDetectContextTestAccess::getReportFunction() == nullptr );
        sw::RaceDetectContext::ReportFunctionSubscription registration = sw::RaceDetectContext::registerReportFunction( &ignoreDataRaceReportForTest );
        SW_EXPECT_TRUE( registration.isActive() );
        {
            sw::test::ScopedAssertCapture capture;
            SW_EXPECT_LOG( SW_ASSERT_LOG_ID ); // 이중 등록 단언은 이 테스트가 보려는 대상이다
            const sw::RaceDetectContext::ReportFunctionSubscription second = sw::RaceDetectContext::registerReportFunction( &ignoreDataRaceReportForTestOther );
            SW_EXPECT_FALSE( second.isActive() );
            if ( sw::test::ScopedAssertCapture::kAssertsAreActive )
                SW_EXPECT_EQUAL( 1u, capture.getCount() );
        }
        SW_EXPECT_TRUE( RaceDetectContextTestAccess::getReportFunction() == &ignoreDataRaceReportForTest );
        registration.reset();
    }
    SW_EXPECT_TRUE( RaceDetectContextTestAccess::getReportFunction() == pHostReport );
}

/**
 * @brief [DataRaceDetectorTest] 시동 때 걸린 보고 함수(`DataRaceReporter`)는 어떤 겹침인지 · 어느 컨텍스트인지 · 읽기와 쓰기 수를 한 줄로 적고, 호출 스택 줄을 잇는다
 */
SW_TEST_CASE( DataRaceDetectorTest, HostReporterLogsTheMessageCountsAndCallStack )
{
    const DataRaceReportFunction pReport = RaceDetectContextTestAccess::getReportFunction();
    SW_REQUIRE_TRUE( pReport != nullptr );
    SW_EXPECT_LOG( "DataRaceDetector.ContextReadersWriters" );
    SW_EXPECT_LOG( "DataRaceDetector.StackFrame" );

    mutex          lineMutex;
    vector<string> listLine;
    Subscription   subscription = Logger::registerGlobalListener( SW_DELEGATE_LAMBDA( LogWrittenDelegate, [&lineMutex, &listLine]( const LogEntry& entry )
      {
        scoped_lock<mutex> lock{ lineMutex };
        listLine.push_back( entry._message );
    } ) );
    const RaceDetectContext context{};
    pReport( "테스트가 부른 겹침", &context, 2, 1 );
    subscription.reset();

    bool bReported = false;
    for ( const string& line : listLine )
    {
        const bool bMessageLine = line.find( "테스트가 부른 겹침" ) != string::npos;
        if ( bMessageLine && line.find( "readers: 2, writers: 1" ) != string::npos )
            bReported = true;
    }
    SW_EXPECT_TRUE_MSG( bReported, "보고 줄에 겹침 글과 읽기 · 쓰기 수가 없다" );
}

SW_TEST_FILE_END()
