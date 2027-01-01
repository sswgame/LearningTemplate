#include "pch.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestServiceCommitRunner )

// ServiceCommitRunnerTest — 커밋의 유일한 길: 충돌이면 시도 함수를 다시 부르고 시도마다 다시 읽으며, 상한까지 충돌하면 답은 kBusy 하나이고 로그를 남기고, 적용됐는지 모르는 실패는 다시 하지 않는다.

using namespace sw;

namespace
{
    const hashed_string kTable{ "runner_test" };

    enum class TestCommitResult : uint8
    {
        Ok = 0,
        Taken
    };
    using TestCommitServiceResult = OnlineServiceResult<TestCommitResult>;

    /** @brief 레코드 하나의 바이트를 하나 늘립니다(읽고 덮어쓴다). 부른 시도 수를 셉니다. */
    TestCommitServiceResult appendByte( IServiceStoreConnection& connection, int32& outAttemptCount )
    {
        outAttemptCount = 0;
        return ServiceCommitRunner::run<TestCommitServiceResult>( connection, "Test.Append", [&]( ServiceCommitAttempt& attempt ) -> optional<TestCommitServiceResult>
        {
            ++outAttemptCount;
            ServiceRecord record;
            if ( attempt.readRecord( kTable, "row", record ) == ServiceStoreResult::Unavailable )
                return TestCommitServiceResult::fail( OnlineError::kUnavailable );
            vector<uint8> grown = ServiceStoreTestAccess::getBytes( record );
            grown.push_back( 1 );
            ServiceTransaction transaction;
            ServiceStoreTestAccess::putBytes( transaction, kTable, "row", std::move( grown ) ); // 조건을 적지 않아도 시도의 읽기 집합이 읽은 버전을 건다
            const ServiceStoreResult committed = attempt.commit( transaction );
            if ( committed == ServiceStoreResult::Conflict )
                return nullopt;
            return committed == ServiceStoreResult::Ok ? TestCommitServiceResult{ TestCommitResult::Ok } : TestCommitServiceResult::fail( OnlineError::kUnavailable );
        } );
    }

    /** @brief 레코드 하나를 읽고 지는 백필 단계입니다(쪽 실패). */
    class FailingBackfillStep final : public ServiceBackfillRecord::IStep
    {
    public:
        [[nodiscard]] ServiceStoreResult runPage( IServiceStoreConnection& connection, string_view /*cursor*/, int32 /*maxCount*/, ServiceTransaction& /*inoutTransaction*/,
                                                  ServiceBackfillRecord::IStep::Page& /*outPage*/ ) override
        {
            ServiceRecord record;
            (void)connection.readRecord( kTable, "page", record );
            return ServiceStoreResult::Unavailable;
        }
    };

    void touchRow( MemoryServiceDatabase& database, const utf8* pKey )
    {
        ServiceTransaction transaction;
        ServiceStoreTestAccess::putBytes( transaction, kTable, pKey, vector<uint8>{ 1 } );
        SW_EXPECT_TRUE( database.commit( transaction ) == ServiceStoreResult::Ok );
    }

    size_t readRowSize( MemoryServiceDatabase& database )
    {
        ServiceRecord record;
        return database.readRecord( kTable, "row", record ) == ServiceStoreResult::Ok ? ServiceStoreTestAccess::getBytes( record ).size() : 0;
    }
} // namespace

/** @brief [ServiceCommitRunnerTest] 충돌이면 다시 읽어 다시 하고, 한 번만 쓴다 */
SW_TEST_CASE( ServiceCommitRunnerTest, ConflictRunsTheAttemptAgain )
{
    MemoryServiceDatabase     database;
    UnreliableStoreConnection unreliable( database );
    unreliable._conflictCount = 3;
    int32 attemptCount        = 0;
    SW_EXPECT_TRUE( appendByte( unreliable, attemptCount ) == TestCommitResult::Ok );
    SW_EXPECT_EQUAL( 4, attemptCount );
    SW_EXPECT_EQUAL( size_t{ 1 }, readRowSize( database ) );
}

/** @brief [ServiceCommitRunnerTest] 상한까지 충돌하면 답은 kBusy 하나이고 쓰지 않으며 일 이름으로 알린다 */
SW_TEST_CASE( ServiceCommitRunnerTest, ExhaustedConflictsAnswerBusyAndWriteNothing )
{
    SW_EXPECT_LOG( "ServiceStore.ConflictRetriesExhausted" );
    MemoryServiceDatabase     database;
    UnreliableStoreConnection unreliable( database );
    unreliable._conflictCount             = 1000;
    int32                    attemptCount = 0;
    const TestCommitServiceResult result       = appendByte( unreliable, attemptCount );
    SW_EXPECT_TRUE( result.hasError( OnlineError::kBusy ) );
    SW_EXPECT_EQUAL( OnlineLimit::kMaxConflictRetry, attemptCount );
    SW_EXPECT_EQUAL( OnlineLimit::kMaxConflictRetry, unreliable._commitCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, readRowSize( database ) );
}

/** @brief [ServiceCommitRunnerTest] 적용됐는지 모르는 커밋은 다시 하지 않는다 — 다시 하면 두 번 쓴다 */
SW_TEST_CASE( ServiceCommitRunnerTest, UnknownResultIsNotRetried )
{
    MemoryServiceDatabase     database;
    UnreliableStoreConnection unreliable( database );
    unreliable._lostReplyCount = 1;
    int32 attemptCount         = 0;
    SW_EXPECT_TRUE( appendByte( unreliable, attemptCount ).hasError( OnlineError::kUnavailable ) );
    SW_EXPECT_EQUAL( 1, attemptCount );
    SW_EXPECT_EQUAL( size_t{ 1 }, readRowSize( database ) );
}

/** @brief [ServiceCommitRunnerTest] 시도 사이에 남이 쓴 값 위에 이어 쓴다 — 첫 시도의 읽기로 덮지 않는다 */
SW_TEST_CASE( ServiceCommitRunnerTest, EveryAttemptReadsAgain )
{
    MemoryServiceDatabase    database;
    int32                    attemptCount = 0;
    const ServiceStoreResult result       = ServiceCommitRunner::run<ServiceStoreResult>( database, "Test.Race", [&]( ServiceCommitAttempt& attempt ) -> optional<ServiceStoreResult>
          {
        ServiceRecord record;
        (void)attempt.readRecord( kTable, "row", record ); // 행이 없어도 빈 값으로 이어 간다 — 결과는 끝의 행 크기로 본다
        if ( ++attemptCount == 1 ) // 읽은 뒤 커밋 앞에 다른 서버가 쓴다
        {
            ServiceTransaction other;
            ServiceStoreTestAccess::putBytes( other, kTable, "row", vector<uint8>{ 7, 7 } );
            SW_EXPECT_TRUE( database.commit( other ) == ServiceStoreResult::Ok );
        }
        vector<uint8> grown = ServiceStoreTestAccess::getBytes( record );
        grown.push_back( 1 );
        ServiceTransaction transaction;
        ServiceStoreTestAccess::putBytes( transaction, kTable, "row", std::move( grown ) );
        const ServiceStoreResult committed = attempt.commit( transaction );
        if ( committed == ServiceStoreResult::Conflict )
            return nullopt;
        return committed;
    } );
    SW_EXPECT_TRUE( result == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, attemptCount );
    SW_EXPECT_EQUAL( size_t{ 3 }, readRowSize( database ) );
}

/** @brief [ServiceCommitRunnerTest] 백필 쪽은 앞 일의 읽기를 끌고 오지 않고, 커밋 없이 진 쪽의 읽기도 다음 커밋의 조건이 되지 않는다 */
SW_TEST_CASE( ServiceCommitRunnerTest, BackfillPageReadsStayInThePage )
{
    MemoryServiceDatabase    database;
    ServiceReadSetConnection connection( database );
    ServiceRecord            record;
    (void)connection.readRecord( kTable, "before", record ); // 커밋 없이 끝난 앞 일의 읽기
    touchRow( database, "before" );

    const ServiceRecordTable<ServiceBackfillRecord> progressTable{ "runner_backfill" };
    FailingBackfillStep                             step;
    ServiceBackfillReport                           report;
    SW_EXPECT_TRUE( ServiceBackfillRecord::runPage( connection, progressTable, "job", 1, Duration::zero(), UnixMilliseconds{ 1 }, 8, step, report ) ==
                    ServiceStoreResult::Unavailable );
    touchRow( database, "page" );

    ServiceTransaction transaction;
    ServiceStoreTestAccess::putBytes( transaction, kTable, "after", vector<uint8>{ 1 } );
    SW_EXPECT_TRUE( ServiceCommitRunner::commitOnce( connection, transaction ) == ServiceStoreResult::Ok );
}

/** @brief [ServiceCommitRunnerTest] 서버 설정의 레코드 상한을 넘는 쓰기는 이름을 남기고 커밋되지 않으며, 상한 크기까지는 쓴다 */
SW_TEST_CASE( ServiceCommitRunnerTest, RecordOverTheConfiguredLimitIsNotWritten )
{
    SW_EXPECT_LOG( "ServiceStore.RecordOverLimit" );
    MemoryServiceDatabase     database;
    ServiceStoreCommitContext context;
    context._maxRecordBytes.store( 64 );
    ServiceReadSetConnection connection( database, &context );
    const auto               write = [&connection]( size_t byteCount )
    {
        ServiceTransaction transaction;
        ServiceStoreTestAccess::putBytes( transaction, kTable, "row", vector<uint8>( byteCount, uint8{ 1 } ) );
        return ServiceCommitRunner::commitOnce( connection, transaction );
    };
    SW_EXPECT_TRUE( write( 65 ) == ServiceStoreResult::Invalid );
    SW_EXPECT_EQUAL( size_t{ 0 }, readRowSize( database ) );
    SW_EXPECT_TRUE( write( 64 ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( size_t{ 64 }, readRowSize( database ) );
}

SW_TEST_FILE_END()
