// ServiceSchedulerTest: 예약 작업: 회차 계산, 회차마다 서버 하나만 실행, 임대가 지나면 이어받기, 지나친 회차, 저장소 실패 뒤 다시 하기. ServiceTTLTest — 보존 기간 쓸기와 그 예약 작업(메모리 저장소, nogpu).
#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/fixed_string.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceBackfillJob.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceTTLMonitor.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceBackfillRecord.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/MemoryServiceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Online/Store/Server/ServiceStoreEntryTestUtil.h"

SW_TEST_FILE_BEGIN( TestServiceScheduler )

using namespace sw;

namespace
{
    /** @struct ServiceTTLRuleTestAccess @brief `ServiceTTLRule` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceTTLRuleTestAccess
    {
        static constexpr const utf8* kGetBackfillTable = "getBackfillTable";

        static const ServiceRecordTable<ServiceBackfillRecord>& getBackfillTable() { return test::ReflectedMethod<const ServiceRecordTable<ServiceBackfillRecord>&()>::callStatic<ServiceTTLRule>( kGetBackfillTable ); }
    };
} // namespace

/** @brief 지운 수와 쓸기 작업의 도는 중 표시를 `PROPERTY( NoSave )` 개발 구성 칸으로 읽는 테스트 창구입니다. */
struct ServiceTTLMonitorTestAccess
{
    static constexpr const utf8* kLastDeletedCountField = "_lastDeletedCount";

    static constexpr const utf8* kSweepJobField = "_sweepJob";

    static int64 getLastDeletedCount( const ServiceTTLMonitor& monitor ) { return test::ReflectedFieldRead::read<int64>( monitor, kLastDeletedCountField ); }
    static bool  isRunning( const ServiceTTLMonitor& monitor ) { return test::ReflectedFieldRead::readReference<ServicePeriodicJob>( monitor, kSweepJobField ).isRunning(); }
};

/** @brief 저장소에 맡기고 아직 회수하지 않은 작업 수를 `PROPERTY( NoSave )` 개발 구성 칸 `_store` 로 읽는 테스트 창구입니다. */
struct ServiceSchedulerTestAccess
{
    static constexpr const utf8* kStoreField = "_store";

    static int32 getPendingJobCount( const ServiceScheduler& scheduler ) { return test::ReflectedFieldRead::readReference<ServiceStoreTracker>( scheduler, kStoreField ).getOpenCount(); }
};

namespace
{
    constexpr UnixMilliseconds kNow{ 1700000000000ll }; // 2023-11-14 22:13:20 UTC, 화요일
    constexpr Duration         kMinute = Duration::fromSeconds( 60 );
    constexpr Duration         kDay    = Duration::fromSeconds( constant::time::kSecondsPerDay );
    constexpr UnixMilliseconds kDayStart{ ( kNow.count() / kDay.toMilliseconds() ) * kDay.toMilliseconds() }; // 달력 나눗셈은 정수 틱으로 한다

    struct RunSink
    {
        vector<ScheduledRun> _listRun{};

        void onRun( const ScheduledRun& run ) { _listRun.push_back( run ); }
    };

    ServiceScheduler::ScheduleDef makeDaily( int32 minuteOfDay = 0 )
    {
        ServiceScheduler::ScheduleDef definition;
        definition._jobID       = "daily.reward";
        definition._type        = ScheduleType::Daily;
        definition._minuteOfDay = minuteOfDay;
        return definition;
    }

    struct SchedulerFixture
    {
        MemoryServiceDatabase _database;
        MemoryServiceStore    _store;
        ServiceScheduler      _first;
        ServiceScheduler      _second;
        RunSink               _firstSink;
        RunSink               _secondSink;

        explicit SchedulerFixture( const ServiceScheduler::ScheduleDef& definition = makeDaily() )
            : _database{}
            , _store{ &_database }
            , _first{}
            , _second{}
            , _firstSink{}
            , _secondSink{}
        {
            _first.initialize( _store, 1 );
            _second.initialize( _store, 2 );
            SW_EXPECT_TRUE( _first.registerJob( definition, SW_DELEGATE_METHOD( ScheduledJobFunction, &RunSink::onRun, &_firstSink ) ) );
            SW_EXPECT_TRUE( _second.registerJob( definition, SW_DELEGATE_METHOD( ScheduledJobFunction, &RunSink::onRun, &_secondSink ) ) );
        }

        void poll()
        {
            while ( _store.pollCompletions() > 0 )
            {
            }
        }

        void updateBoth( UnixMilliseconds now )
        {
            _first.update( now );
            _second.update( now );
            poll();
        }
    };

    bool readLeadingTime( const ServiceRecord& record, UnixMilliseconds& outTime )
    {
        if ( ServiceStoreTestAccess::getBytes( record ).size() < sizeof( int64 ) )
            return false;
        int64 timeMs = 0;
        Memory::copy( &timeMs, ServiceStoreTestAccess::getBytes( record ).data(), sizeof( int64 ) );
        outTime = UnixMilliseconds{ timeMs };
        return true;
    }

    struct TTLFixture
    {
        MemoryServiceDatabase _database;
        hashed_string         _table{ "ttl_test" };
        ServiceIndexTable     _ttlIndexTable{ "ttl_test_index" }; ///< TTL 색인 규칙용이다

        void put( string_view key, UnixMilliseconds time )
        {
            const int64   timeMs = time.count(); // 레코드 앞 8 바이트에 틱 수를 싣는다
            vector<uint8> bytes( sizeof( int64 ) );
            Memory::copy( bytes.data(), &timeMs, sizeof( int64 ) );
            ServiceTransaction transaction;
            ServiceStoreTestAccess::putBytes( transaction, _table, key, bytes, ServiceRecord::kAbsentVersion );
            SW_REQUIRE_TRUE( _database.commit( transaction ) == ServiceStoreResult::Ok );
        }

        ServiceTTLRule makeRule( Duration expireAfter = Duration::fromSeconds( 1 ) ) const
        {
            ServiceTTLRule rule;
            rule._table             = _table;
            rule._expireAfter       = expireAfter;
            rule._pfnReadTime       = &readLeadingTime;
            rule._maxScanPerSweep   = 100;
            rule._maxDeletePerSweep = 100;
            return rule;
        }

        int32 count() const { return _database.countRecords( _table ); }

        void putIndex( UnixMilliseconds time, string_view target )
        {
            ServiceTransaction transaction;
            transaction.put( _ttlIndexTable, ServiceTTLRule::makeTTLIndexKey( time, target ), ServiceRecord::kAnyVersion );
            SW_REQUIRE_TRUE( _database.commit( transaction ) == ServiceStoreResult::Ok );
        }

        ServiceTTLRule makeIndexRule( Duration expireAfter = Duration::fromSeconds( 1 ) ) const
        {
            ServiceTTLRule rule = makeRule( expireAfter );
            rule._ttlIndexTable = _ttlIndexTable;
            return rule;
        }

        int32 countIndex() const { return _database.countRecords( _ttlIndexTable ); }
    };

    /** @brief 지우는 레코드마다 이월 줄 하나를 같은 트랜잭션에 붙입니다(원장 분개 → 이월 모양). */
    ServiceStoreResult stageCarryPerRecord( IServiceStoreConnection& connection, const vector<const ServiceRecord*>& listErased, ServiceTransaction& inoutTransaction )
    {
        (void)connection;
        const ServiceIndexTable carryTable{ "ttl_test_carry" };
        for ( const ServiceRecord* pRecord : listErased )
        {
            inoutTransaction.put( carryTable, pRecord->_key, ServiceRecord::kAnyVersion );
        }
        return ServiceStoreResult::Ok;
    }
} // namespace

/** @brief [ServiceSchedulerTest] 일일 회차: 오늘 시각이 지났으면 오늘, 아직이면 어제다 */
SW_TEST_CASE( ServiceSchedulerTest, DailyOccurrence )
{
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( makeDaily( 60 ), kNow ) == kDayStart + 60 * kMinute );
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( makeDaily( 23 * 60 ), kNow ) == kDayStart - kDay + 23 * 60 * kMinute );
    const UnixMilliseconds exact{ kDayStart + 22 * 60 * kMinute };
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( makeDaily( 22 * 60 ), exact ) == exact ); // 정각은 그 회차다
    SW_EXPECT_FALSE( ServiceScheduler::computeLatestOccurrence( makeDaily(), UnixMilliseconds{ -1 } ).has_value() );
}

/** @brief [ServiceSchedulerTest] 주간 회차: 요일은 월요일 0 이고, 오늘이 그 요일이어도 시각 전이면 지난주다 */
SW_TEST_CASE( ServiceSchedulerTest, WeeklyOccurrence )
{
    ServiceScheduler::ScheduleDef weekly;
    weekly._jobID = "weekly.reset";
    weekly._type  = ScheduleType::Weekly;

    weekly._dayOfWeek = 0; // 월요일 - 어제다
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( weekly, kNow ) == kDayStart - kDay );
    weekly._dayOfWeek = 1; // 화요일 - 오늘이다
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( weekly, kNow ) == kDayStart );
    weekly._minuteOfDay = 23 * 60; // 오늘 저녁 전이다
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( weekly, kNow ) == kDayStart - 7 * kDay + 23 * 60 * kMinute );
    weekly._minuteOfDay = 0;
    weekly._dayOfWeek   = 2; // 수요일 - 지난주다
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( weekly, kNow ) == kDayStart - 6 * kDay );
}

/** @brief [ServiceSchedulerTest] 기간은 [시작, 끝) 안에서 시작 시각 하나이고, 간격은 UTC 0 기준 배수다 */
SW_TEST_CASE( ServiceSchedulerTest, WindowAndIntervalOccurrence )
{
    ServiceScheduler::ScheduleDef window;
    window._jobID       = "window.event";
    window._type        = ScheduleType::Window;
    window._windowStart = kNow - Duration::fromMilliseconds( 10 );
    window._windowEnd   = kNow + Duration::fromMilliseconds( 10 );
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( window, kNow ) == window._windowStart );
    SW_EXPECT_FALSE( ServiceScheduler::computeLatestOccurrence( window, window._windowEnd ).has_value() );
    SW_EXPECT_FALSE( ServiceScheduler::computeLatestOccurrence( window, window._windowStart - Duration::fromMilliseconds( 1 ) ).has_value() );

    ServiceScheduler::ScheduleDef interval;
    interval._jobID    = "interval.sweep";
    interval._type     = ScheduleType::Interval;
    interval._interval = 10 * kMinute;
    SW_EXPECT_TRUE( ServiceScheduler::computeLatestOccurrence( interval, kNow ) == UnixMilliseconds{ ( kNow.count() / ( 10 * kMinute ).toMilliseconds() ) * ( 10 * kMinute ).toMilliseconds() } );
}

/** @brief [ServiceSchedulerTest] 일정 검사: 작업 id 글자 · 시각 범위 · 요일 · 기간 · 간격 상한. 틀리면 등록하지 않는다 */
SW_TEST_CASE( ServiceSchedulerTest, DefinitionRules )
{
    SW_EXPECT_LOG( "ServiceScheduler.IgnoredScheduledJobInvalid" );
    SW_EXPECT_TRUE( ServiceScheduler::isValidDefinition( makeDaily() ) );

    ServiceScheduler::ScheduleDef bad = makeDaily();
    bad._jobID                        = "Upper/Case";
    SW_EXPECT_FALSE( ServiceScheduler::isValidDefinition( bad ) );
    bad._jobID.clear();
    SW_EXPECT_FALSE( ServiceScheduler::isValidDefinition( bad ) );
    SW_EXPECT_FALSE( ServiceScheduler::isValidDefinition( makeDaily( 24 * 60 ) ) );
    SW_EXPECT_FALSE( ServiceScheduler::isValidDefinition( makeDaily( -1 ) ) );

    ServiceScheduler::ScheduleDef weekly = makeDaily();
    weekly._type                         = ScheduleType::Weekly;
    weekly._dayOfWeek                    = 7;
    SW_EXPECT_FALSE( ServiceScheduler::isValidDefinition( weekly ) );

    ServiceScheduler::ScheduleDef window = makeDaily();
    window._type                         = ScheduleType::Window;
    window._windowStart                  = UnixMilliseconds{ 10 };
    window._windowEnd                    = UnixMilliseconds{ 10 };
    SW_EXPECT_FALSE( ServiceScheduler::isValidDefinition( window ) );

    ServiceScheduler::ScheduleDef interval = makeDaily();
    interval._type                         = ScheduleType::Interval;
    interval._interval                     = kMinute - Duration::fromMilliseconds( 1 );
    SW_EXPECT_FALSE( ServiceScheduler::isValidDefinition( interval ) );

    ServiceScheduler scheduler;
    RunSink          sink;
    SW_EXPECT_FALSE( scheduler.registerJob( bad, SW_DELEGATE_METHOD( ScheduledJobFunction, &RunSink::onRun, &sink ) ) );
    SW_EXPECT_FALSE( scheduler.registerJob( makeDaily(), ScheduledJobFunction{} ) );
}

/** @brief [ServiceSchedulerTest] 회차마다 서버 하나만 돈다. 끝낸 회차는 다른 서버가 임대 뒤에도 다시 돌지 않고, 다음 회차에 다시 돈다 */
SW_TEST_CASE( ServiceSchedulerTest, ExactlyOneServerRunsAnOccurrence )
{
    SchedulerFixture fixture;
    fixture.updateBoth( kNow );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );
    SW_EXPECT_TRUE( fixture._secondSink._listRun.empty() );
    const ScheduledRun run = fixture._firstSink._listRun[0];
    SW_EXPECT_EQUAL( kDayStart.count(), run._occurrence.count() );

    fixture._first.completeRun( run, true );
    fixture.poll();
    SW_EXPECT_EQUAL( 0, ServiceSchedulerTestAccess::getPendingJobCount( fixture._first ) );

    const UnixMilliseconds afterLease = kNow + ServiceScheduler::ScheduleDef{}._lease + Duration::fromMilliseconds( 1 );
    fixture.updateBoth( afterLease );
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );
    SW_EXPECT_TRUE( fixture._secondSink._listRun.empty() );

    fixture.updateBoth( kNow + kDay );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._firstSink._listRun.size() + fixture._secondSink._listRun.size() );
}

/** @brief [ServiceSchedulerTest] 실행하던 서버가 끝을 적지 못하면 임대가 지난 뒤 다른 서버가 이어받는다. 옛 서버의 끝 기록은 이어받은 레코드를 덮지 않는다 */
SW_TEST_CASE( ServiceSchedulerTest, ExpiredLeaseIsTakenOver )
{
    SW_EXPECT_LOG( "ServiceScheduler.CouldNotRecordEnd" );
    SchedulerFixture fixture;
    fixture.updateBoth( kNow );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );

    fixture._second.update( kNow + Duration::fromMilliseconds( 1000 ) ); // 아직 임대 안이다
    fixture.poll();
    SW_EXPECT_TRUE( fixture._secondSink._listRun.empty() );

    const UnixMilliseconds afterLease = kNow + ServiceScheduler::ScheduleDef{}._lease;
    fixture._second.update( UnixMilliseconds{ afterLease } );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._secondSink._listRun.size() );
    const ScheduledRun taken = fixture._secondSink._listRun[0];
    SW_EXPECT_EQUAL( kDayStart.count(), taken._occurrence.count() );

    fixture._first.completeRun( fixture._firstSink._listRun[0], true ); // 옛 서버가 뒤늦게 끝을 적는다
    fixture.poll();
    fixture._second.completeRun( taken, true );
    fixture.poll();
}

/** @brief [ServiceSchedulerTest] 꺼져 있어 지나친 회차는 가장 최근 하나만 돈다 */
SW_TEST_CASE( ServiceSchedulerTest, MissedOccurrencesRunOnce )
{
    SchedulerFixture fixture;
    fixture._first.update( kNow + 5 * kDay );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );
    SW_EXPECT_EQUAL( ( kDayStart + 5 * kDay ).count(), fixture._firstSink._listRun[0]._occurrence.count() );
    fixture._first.update( kNow + 5 * kDay + Duration::fromMilliseconds( 1 ) );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );
}

/** @brief [ServiceSchedulerTest] 저장소가 실패하면 처리기를 부르지 않고, 백오프 전에는 다시 묻지 않으며, 그 뒤에 돈다 */
SW_TEST_CASE( ServiceSchedulerTest, StoreFailureRetriesLater )
{
    constexpr Duration     kFirstDelay = Duration::fromSeconds( 5 ); // 첫 대기는 [0, 5 초], 둘째는 [2.5 초, 5 초]
    const UnixMilliseconds now{ kNow };
    SchedulerFixture       fixture;
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    fixture._first.update( now );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._firstSink._listRun.empty() );

    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    fixture._first.update( now + kFirstDelay );
    SW_EXPECT_EQUAL( 1, ServiceSchedulerTestAccess::getPendingJobCount( fixture._first ) );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._firstSink._listRun.empty() );

    fixture._first.update( now + kFirstDelay + kFirstDelay / 2 - Duration::fromMilliseconds( 1 ) );
    SW_EXPECT_EQUAL( 0, ServiceSchedulerTestAccess::getPendingJobCount( fixture._first ) );

    fixture._first.update( now + kFirstDelay * 2 );
    fixture.poll();
    SW_EXPECT_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );
}

/** @brief [ServiceSchedulerTest] 실패로 끝낸 회차도 끝난 것이다 - 처리기가 멱등이어도 다른 서버가 다시 돌지 않고 다음 회차를 기다린다 */
SW_TEST_CASE( ServiceSchedulerTest, FailedRunIsFinished )
{
    SchedulerFixture fixture;
    fixture._first.update( kNow );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );
    fixture._first.completeRun( fixture._firstSink._listRun[0], false );
    fixture.poll();
    fixture._second.update( kNow + Duration::fromMilliseconds( 1 ) );
    fixture.poll();
    SW_EXPECT_TRUE( fixture._secondSink._listRun.empty() );
}

/**
 * @brief [ServiceSchedulerTest] 끝 기록은 차지한 레코드를 고쳐 쓴다 - 차지 시작 시각과 새 빌드가 더한 모르는 칸이 남는다
 * @details 결함: 끝 쓰기가 새 레코드를 지어 덮어 `_start` 가 끝 시각이 되고 `_unknownProperties` 가 지워졌다.
 */
SW_TEST_CASE( ServiceSchedulerTest, FinishKeepsClaimStartAndUnknownProperties )
{
    SchedulerFixture fixture;
    fixture._first.update( kNow );
    fixture.poll();
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() );

    // 새 빌드가 차지 레코드에 칸을 더해 둔 것처럼 모르는 칸을 붙여 다시 쓴다(같은 버전 위).
    vector<ServiceRecord> listRecord;
    SW_REQUIRE_TRUE( ServiceRecordReader::readPage( fixture._database, ServiceScheduler::getTable(), string_view{}, string_view{}, 10, SortOrder::Ascending, listRecord )._result == ServiceStoreResult::Ok );
    SW_REQUIRE_EQUAL( size_t( 1 ), listRecord.size() );
    ServiceScheduleRunRecord claimed;
    SW_REQUIRE_TRUE( ServiceScheduler::getTable().decode( listRecord[0], claimed ) );
    vector<uint8> fieldBytes;
    ByteOrderCodec::appendUint32( fieldBytes, 7u );
    claimed._unknownProperties._listValue.push_back(
        SchemaOrphanValue::makeBinary( {}, hashed_string( "_newerField" ).getHash(), 0, fieldBytes.data(), static_cast<uint32>( fieldBytes.size() ), kCurrentBinaryWireVersion ) );
    ServiceTransaction rewrite;
    rewrite.put( ServiceScheduler::getTable(), listRecord[0]._key, claimed, listRecord[0]._version );
    ServiceCommitResult info;
    SW_REQUIRE_TRUE( ServiceCommitRunner::commitOnce( fixture._database, rewrite, &info ) == ServiceStoreResult::Ok );
    ScheduledRun run = fixture._firstSink._listRun[0];
    run._runToken    = info._commitVersion;

    fixture._first.update( kNow + Duration::fromSeconds( 30 ) ); // 끝 시각이 차지 시각과 달라지게
    fixture._first.completeRun( run, true );
    fixture.poll();
    ServiceScheduleRunRecord finished;
    SW_REQUIRE_TRUE( ServiceScheduler::getTable().read( fixture._database, listRecord[0]._key, finished ) == ServiceStoreResult::Ok );
    SW_EXPECT_TRUE( finished._state == RunState::Succeeded );
    SW_EXPECT_EQUAL( kNow.count(), finished._start.count() );
    SW_EXPECT_EQUAL( ( kNow + Duration::fromSeconds( 30 ) ).count(), finished._end.count() );
    SW_EXPECT_EQUAL( size_t( 1 ), finished._unknownProperties._listValue.size() );
}

/** @brief [ServiceSchedulerTest] TTL: 회차마다 쌓이는 차지 레코드를 끝난 뒤 기간이 지나면 지운다. 레코드보다 긴 구간 작업은 등록을 거절한다(감사 O-9) */
SW_TEST_CASE( ServiceSchedulerTest, RunRecordsExpireAndLongWindowsAreRefused )
{
    SW_EXPECT_LOG( "ServiceScheduler.WindowOutlivesRunRecord" );
    SchedulerFixture fixture;
    fixture.updateBoth( kNow );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._firstSink._listRun.size() + fixture._secondSink._listRun.size() );
    ServiceScheduler&  winner = fixture._firstSink._listRun.empty() ? fixture._second : fixture._first;
    const ScheduledRun run    = fixture._firstSink._listRun.empty() ? fixture._secondSink._listRun[0] : fixture._firstSink._listRun[0];
    winner.update( kNow + Duration::fromMilliseconds( 10 ) );
    winner.completeRun( run, true );
    fixture.poll();
    SW_REQUIRE_EQUAL( 1, fixture._database.countRecords( ServiceScheduler::getTable() ) );

    ServiceTTLRule              rule = ServiceScheduler::makeRunTTLRule( Duration::fromSeconds( 1 ) );
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 500 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( ServiceScheduler::getTable() ) ); // 아직 기간 안이다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( ServiceScheduler::getTable() ) );
    SW_EXPECT_EQUAL( 0, fixture._database.countRecords( hashed_string( "service_schedule_expiry" ) ) ); // 차지 줄 · 끝 줄 둘 다 지웠다

    ServiceScheduler guarded;
    guarded.initialize( fixture._store, 3 );
    guarded.setRunTTL( Duration::fromSeconds( 1 ) );
    ServiceScheduler::ScheduleDef window;
    window._jobID       = "window.job";
    window._type        = ScheduleType::Window;
    window._windowStart = kNow;
    window._windowEnd   = kNow + Duration::fromMilliseconds( 1000 );
    RunSink sink;
    SW_EXPECT_FALSE( guarded.registerJob( window, SW_DELEGATE_METHOD( ScheduledJobFunction, &RunSink::onRun, &sink ) ) );
    window._windowEnd = kNow + Duration::fromMilliseconds( 999 );
    SW_EXPECT_TRUE( guarded.registerJob( window, SW_DELEGATE_METHOD( ScheduledJobFunction, &RunSink::onRun, &sink ) ) );
    guarded.shutdown();
}

/** @brief [ServiceTTLTest] 보존 기간이 지난 것만 지운다. 경계는 지난 것이고, 시각을 읽지 못하는 레코드는 남긴다 */
SW_TEST_CASE( ServiceTTLTest, DeletesOnlyExpired )
{
    TTLFixture fixture;
    fixture.put( "a.old", kNow - Duration::fromMilliseconds( 2000 ) );
    fixture.put( "b.edge", kNow - Duration::fromMilliseconds( 1000 ) );
    fixture.put( "c.new", kNow - Duration::fromMilliseconds( 999 ) );
    ServiceTransaction unreadable;
    ServiceStoreTestAccess::putBytes( unreadable, fixture._table, "d.bad", vector<uint8>{ 1 }, ServiceRecord::kAbsentVersion );
    SW_REQUIRE_TRUE( fixture._database.commit( unreadable ) == ServiceStoreResult::Ok );

    ServiceTTLRule              rule = fixture.makeRule();
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, report._deletedCount );
    SW_EXPECT_EQUAL( 4, report._scannedCount );
    SW_EXPECT_EQUAL( SW_TRUE, report._bWrapped );
    SW_EXPECT_EQUAL( 2, fixture.count() );
    SW_EXPECT_TRUE( rule._cursor.empty() );
}

/** @brief [ServiceTTLTest] 상한에 닿으면 커서를 남겨 다음 회차가 이어서 지운다 */
SW_TEST_CASE( ServiceTTLTest, LimitsResumeFromCursor )
{
    TTLFixture fixture;
    for ( const utf8* pKey : { "a", "b", "c", "d" } )
    {
        fixture.put( pKey, kNow - Duration::fromMilliseconds( 2000 ) );
    }
    ServiceTTLRule              rule = fixture.makeRule();
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 2, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, report._deletedCount );
    SW_EXPECT_EQUAL( 2, fixture.count() );
    SW_EXPECT_EQUAL( string( "b" ), rule._cursor );

    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 1, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._scannedCount );
    SW_EXPECT_EQUAL( 1, fixture.count() );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture.count() );
}

/** @brief [ServiceTTLTest] 쓰기가 실패하면 그 결과를 돌려주고 커서가 지나가지 않아 다음 회차가 같은 레코드를 지운다 */
SW_TEST_CASE( ServiceTTLTest, FailedCommitDoesNotSkipRecords )
{
    TTLFixture fixture;
    fixture.put( "a", kNow - Duration::fromMilliseconds( 2000 ) );
    ServiceTTLRule              rule = fixture.makeRule();
    ServiceTTLRule::SweepReport report;
    MemoryServiceDatabaseTestAccess::armFault( fixture._database, ServiceStoreFault::RejectCommit );
    SW_EXPECT_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Unavailable );
    SW_EXPECT_EQUAL( 1, fixture.count() );

    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 0, fixture.count() );
}

/** @brief [ServiceTTLTest] 시각 읽기나 기간이 없는 규칙은 거절한다 */
SW_TEST_CASE( ServiceTTLTest, InvalidRuleIsRefused )
{
    TTLFixture                  fixture;
    ServiceTTLRule              rule = fixture.makeRule( Duration::zero() );
    ServiceTTLRule::SweepReport report;
    SW_EXPECT_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Invalid );
    rule              = fixture.makeRule();
    rule._pfnReadTime = nullptr;
    SW_EXPECT_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Invalid );
}

/** @brief [ServiceTTLTest] TTL 색인: 기간이 지난 줄까지만 읽고, 대상이 없거나 다시 써서 늦춰졌으면 색인 줄만 지운다 */
SW_TEST_CASE( ServiceTTLTest, IndexExpiresByRange )
{
    TTLFixture fixture;
    fixture.put( "a", kNow - Duration::fromMilliseconds( 2000 ) );
    fixture.putIndex( kNow - Duration::fromMilliseconds( 2000 ), "a" );    // 지운다
    fixture.putIndex( kNow - Duration::fromMilliseconds( 1500 ), "gone" ); // 대상이 없다 - 색인 줄만 지운다
    fixture.put( "b", kNow - Duration::fromMilliseconds( 10 ) );
    fixture.putIndex( kNow - Duration::fromMilliseconds( 1200 ), "b" ); // 다시 써서 시각이 늦춰졌다 - 레코드는 남는다
    fixture.putIndex( kNow - Duration::fromMilliseconds( 10 ), "b" );
    fixture.put( "c", kNow - Duration::fromMilliseconds( 5000 ) );
    fixture.putIndex( kNow - Duration::fromMilliseconds( 500 ), "c" ); // 색인이 아직 기간 안이다 - 레코드가 오래됐어도 보지 않는다

    ServiceTTLRule              rule = fixture.makeIndexRule();
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 3, report._scannedCount ); // 기간 안의 줄에서 멈춘다
    SW_EXPECT_EQUAL( 2, fixture.count() );
    SW_EXPECT_EQUAL( 2, fixture.countIndex() );
    SW_EXPECT_TRUE( rule._cursor.empty() );
}

/** @brief [ServiceTTLTest] TTL 색인의 접두어 묶음: 한 쪽보다 큰 묶음도 한 회차에 지우고, 기간 안의 레코드에서 멈춘 뒤 색인 줄을 지운다 */
SW_TEST_CASE( ServiceTTLTest, IndexGroupExpiresPrefix )
{
    TTLFixture fixture;
    for ( int32 index = 0; index < 100; ++index )
    {
        fixed_string<constant::buffer::kMax32> key;
        formatstring( key, "ch/%#", ServiceKeyUtil::makeHex64( static_cast<uint64>( index ) ) );
        fixture.put( key.view(), kNow - Duration::fromMilliseconds( 5000 ) + Duration::fromMilliseconds( index ) );
    }
    fixed_string<constant::buffer::kMax32> inWindowKey;
    formatstring( inWindowKey, "ch/%#", ServiceKeyUtil::makeHex64( 1000 ) );
    fixture.put( inWindowKey.view(), kNow - Duration::fromMilliseconds( 10 ) ); // 기간 안이다
    fixture.put( "other/a", kNow - Duration::fromMilliseconds( 5000 ) );        // 다른 묶음이다
    fixture.putIndex( kNow - Duration::fromMilliseconds( 2000 ), "ch/" );

    ServiceTTLRule              rule = fixture.makeIndexRule();
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 1000, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 100, report._deletedCount );
    SW_EXPECT_EQUAL( 2, fixture.count() );
    SW_EXPECT_EQUAL( 0, fixture.countIndex() );
}

/** @brief [ServiceTTLTest] TTL 색인: 지우기 상한에 닿은 묶음은 색인 줄을 남겨 다음 회차가 이어서 지운다 */
SW_TEST_CASE( ServiceTTLTest, IndexGroupResumesAfterLimit )
{
    TTLFixture fixture;
    for ( int32 index = 0; index < 100; ++index )
    {
        fixed_string<constant::buffer::kMax32> key;
        formatstring( key, "ch/%#", ServiceKeyUtil::makeHex64( static_cast<uint64>( index ) ) );
        fixture.put( key.view(), kNow - Duration::fromMilliseconds( 5000 ) );
    }
    fixture.putIndex( kNow - Duration::fromMilliseconds( 2000 ), "ch/" );
    ServiceTTLRule              rule = fixture.makeIndexRule();
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 10, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 63, report._deletedCount ); // 한 쪽(쓰기 상한 - 색인 줄)을 지운 뒤 상한에 닿았다
    SW_EXPECT_EQUAL( 1, fixture.countIndex() );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 1000, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, fixture.count() );
    SW_EXPECT_EQUAL( 0, fixture.countIndex() );
}

/**
 * @brief [ServiceTTLTest] TTL 색인의 접두어 묶음에 함께 넣는 쓰기(`_pfnStageErase`)가 쓰기 상한을 넘기면 묶음을 줄여 나눠 지운다
 * @details 묶음 한 쪽(63) + 색인 줄이 이미 상한이라, 레코드마다 쓰기를 붙이면 커밋이 Invalid 였고 시각 순 맨 앞 줄이 막혀 그 표의 쓸기가 멈췄다.
 */
SW_TEST_CASE( ServiceTTLTest, IndexGroupSplitsWhenStagedWritesOverflow )
{
    TTLFixture fixture;
    for ( int32 index = 0; index < 100; ++index )
    {
        fixed_string<constant::buffer::kMax32> key;
        formatstring( key, "ch/%#", ServiceKeyUtil::makeHex64( static_cast<uint64>( index ) ) );
        fixture.put( key.view(), kNow - Duration::fromMilliseconds( 5000 ) );
    }
    fixture.putIndex( kNow - Duration::fromMilliseconds( 2000 ), "ch/" );
    ServiceTTLRule rule = fixture.makeIndexRule();
    rule._pfnStageErase = &stageCarryPerRecord;
    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 1000, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 100, report._deletedCount );
    SW_EXPECT_EQUAL( 0, fixture.count() );
    SW_EXPECT_EQUAL( 0, fixture.countIndex() );
    SW_EXPECT_EQUAL( 100, fixture._database.countRecords( hashed_string( "ttl_test_carry" ) ) ); // 지운 만큼 이월이 같은 커밋에 들어갔다
}

/** @brief [ServiceTTLTest] 색인 백필: 색인 없는 기존 레코드를 한 번 훑어 줄을 넣고 지운다. 상한을 넘으면 진행을 남겨 이어 가고, 끝난 뒤에는 다시 훑지 않는다 */
SW_TEST_CASE( ServiceTTLTest, IndexBackfillsLegacyRecordsOnce )
{
    TTLFixture fixture;
    fixture.put( "a", kNow - Duration::fromMilliseconds( 2000 ) );
    fixture.put( "b", kNow - Duration::fromMilliseconds( 1500 ) );
    fixture.put( "c", kNow - Duration::fromMilliseconds( 10 ) );
    ServiceTTLRule rule   = fixture.makeIndexRule();
    rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&readLeadingTime>();
    rule._backfillVersion = 0;

    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 2, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 2, report._backfilledCount ); // 훑기 상한까지만 - 진행은 저장소에 남는다
    SW_EXPECT_EQUAL( 2, report._deletedCount );
    SW_EXPECT_EQUAL( 1, fixture._database.countRecords( ServiceTTLRuleTestAccess::getBackfillTable() ) );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount ); // 이어서 c 만
    SW_EXPECT_EQUAL( 0, report._deletedCount );
    SW_EXPECT_EQUAL( 1, fixture.count() );
    SW_EXPECT_EQUAL( 1, fixture.countIndex() );

    fixture.put( "d", kNow - Duration::fromMilliseconds( 5000 ) ); // 백필이 끝난 뒤 색인 없이 쓴 레코드는 다시 훑지 않는다 - 색인은 쓰는 쪽이 넣는다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, report._backfilledCount );
    SW_EXPECT_EQUAL( 2, fixture.count() );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._deletedCount ); // c 는 색인으로 지운다
    SW_EXPECT_EQUAL( 1, fixture.count() );

    rule._backfillVersion = 1; // 쓰는 쪽의 줄 모양이 바뀌었다 - 새 판은 처음부터 다시 훑어 d 를 줍는다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 2000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 0, fixture.count() );
}

/** @brief [ServiceTTLTest] 색인 키가 키 상한을 넘는 레코드는 백필이 건너뛴다. 넣으면 그 쪽의 커밋이 Invalid 로 져 진행이 서고, 표의 쓸기가 회차마다 백필에서 멈춘다 */
SW_TEST_CASE( ServiceTTLTest, IndexBackfillSkipsRecordsWhoseIndexKeyIsTooLong )
{
    // 틀리면: 백필이 긴 색인 키를 그대로 넣으면 쓸기가 Invalid 를 돌려주고 a 도 지우지 못해 결과 · 지운 수 단언이 진다.
    SW_EXPECT_LOG( "ServiceTTLRule.BackfillIndexKeyTooLong" );
    TTLFixture fixture;
    fixture.put( "a", kNow - Duration::fromMilliseconds( 2000 ) );
    fixture.put( string( static_cast<size_t>( OnlineLimit::kMaxKeySize ), 'b' ), kNow - Duration::fromMilliseconds( 2000 ) ); // 레코드 키는 상한 안이고 색인 키는 넘는다
    ServiceTTLRule rule   = fixture.makeIndexRule();
    rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&readLeadingTime>();
    rule._backfillVersion = 0;

    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount );
    SW_EXPECT_EQUAL( 1, report._deletedCount );
    SW_EXPECT_EQUAL( 1, fixture.count() ); // 긴 키 레코드만 남는다
}

/** @brief [ServiceTTLTest] 색인 백필의 배포 창:창 안에 끝난 바퀴는 처음부터 다시 돌아, 그사이 옛 판 서버가 색인 줄 없이 쓴 레코드를 창이 지난 뒤의 바퀴가 줍는다 */
SW_TEST_CASE( ServiceTTLTest, IndexBackfillRepeatsUntilRolloutWindowEnds )
{
    TTLFixture fixture;
    fixture.put( "a", kNow - Duration::fromMilliseconds( 5000 ) );
    ServiceTTLRule rule   = fixture.makeIndexRule();
    rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&readLeadingTime>();
    rule._backfillVersion = 0;
    rule._backfillRollout = Duration::fromSeconds( 10 );

    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount );
    SW_EXPECT_EQUAL( 0, fixture.count() );
    fixture.put( "b", kNow - Duration::fromMilliseconds( 5000 ) ); // 옛 판 서버가 배포 창 안에서 색인 줄 없이 썼다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 5000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount ); // 창 안의 다음 바퀴가 줍는다
    SW_EXPECT_EQUAL( 0, fixture.count() );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 20000 ), 100, 100, report ) == ServiceStoreResult::Ok ); // 창이 지난 뒤 마지막 바퀴를 시작한다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 30000 ), 100, 100, report ) == ServiceStoreResult::Ok ); // 마지막 바퀴가 끝나 판을 닫는다
    fixture.put( "c", kNow - Duration::fromMilliseconds( 5000 ) );
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow + Duration::fromMilliseconds( 40000 ), 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, report._backfilledCount ); // 판이 끝났다 - 창 뒤의 색인 없는 쓰기는 없다(옛 판 서버가 모두 내려갔다)
    SW_EXPECT_EQUAL( 1, fixture.count() );
}

/**
 * @brief [ServiceTTLTest] 색인 백필: 진행의 판이 규칙의 판보다 높으면(새 빌드가 먼저 돌았다) 옛 빌드는 줄을 넣지도 커서를 옮기지도 않는다
 * @details 변이: 판이 높은 진행을 이어 돌면 옛 빌드가 새 판의 커서를 옮겨 새 판이 그 사이 레코드를 건너뛴다(`ServiceBackfillRecord` 의 판 비교).
 */
SW_TEST_CASE( ServiceTTLTest, IndexBackfillLeavesNewerVersionAlone )
{
    TTLFixture fixture;
    fixture.put( "a", kNow - Duration::fromMilliseconds( 10 ) );
    fixture.put( "b", kNow - Duration::fromMilliseconds( 20 ) );
    ServiceTTLRule rule   = fixture.makeIndexRule( Duration::fromSeconds( 60 ) );
    rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&readLeadingTime>();
    rule._backfillVersion = 2;

    ServiceTTLRule::SweepReport report;
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 1, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 1, report._backfilledCount ); // 새 판이 한 줄을 넣고 커서를 남겼다

    rule._backfillVersion = 1; // 아직 내려가지 않은 옛 빌드다
    SW_REQUIRE_TRUE( ServiceTTLRule::sweep( fixture._database, rule, kNow, 100, 100, report ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( 0, report._backfilledCount );
    ServiceBackfillRecord progress;
    SW_REQUIRE_TRUE( ServiceTTLRuleTestAccess::getBackfillTable().read( fixture._database, "ttl_test/", progress ) == ServiceStoreResult::Ok );
    SW_EXPECT_EQUAL( uint32{ 2 }, progress._version );
    SW_EXPECT_FALSE( progress._bDone );
    SW_EXPECT_EQUAL( string( "a" ), progress._cursor );
}

/** @brief [ServiceTTLTest] 예약 작업: 회차를 차지하면 쓸고 끝을 적는다. 회차 시각을 기준으로 지운다. 규칙이 없으면 등록하지 않고, 틀린 규칙은 거절한다 */
SW_TEST_CASE( ServiceTTLTest, JobSweepsOnSchedule )
{
    SW_EXPECT_LOG( "ServiceTTLMonitor.ServiceTTLMonitorRuleTableNeeds" );
    TTLFixture         fixture;
    MemoryServiceStore store( &fixture._database );
    fixture.put( "a", kDayStart - Duration::fromMilliseconds( 2000 ) );
    fixture.put( "b", kDayStart ); // 회차 시각 기준으로는 아직 남는다

    ServiceScheduler scheduler;
    scheduler.initialize( store, 1 );
    constexpr int32 kMinuteOfDay = 0;

    ServiceTTLMonitor empty;
    SW_EXPECT_TRUE( empty.initialize( store, scheduler, {}, kMinuteOfDay ) );

    ServiceTTLMonitor badRule;
    SW_EXPECT_FALSE( badRule.initialize( store, scheduler, { fixture.makeRule( Duration::zero() ) }, kMinuteOfDay ) );

    ServiceTTLRule unlimited     = fixture.makeRule();
    unlimited._maxDeletePerSweep = 0; // 상한은 설정이 정한다 - 없으면 기동 오류다
    ServiceTTLMonitor noLimit;
    SW_EXPECT_FALSE( noLimit.initialize( store, scheduler, { unlimited }, kMinuteOfDay ) );

    ServiceTTLMonitor job;
    SW_REQUIRE_TRUE( job.initialize( store, scheduler, { fixture.makeRule() }, kMinuteOfDay ) );
    scheduler.update( kNow );
    while ( store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_FALSE( ServiceTTLMonitorTestAccess::isRunning( job ) );
    SW_EXPECT_EQUAL( int64( 1 ), ServiceTTLMonitorTestAccess::getLastDeletedCount( job ) );
    SW_EXPECT_EQUAL( 1, fixture.count() );
    SW_EXPECT_EQUAL( 0, ServiceSchedulerTestAccess::getPendingJobCount( scheduler ) );

    scheduler.update( kNow + Duration::fromMilliseconds( 1 ) ); // 끝낸 회차는 다시 돌지 않는다
    while ( store.pollCompletions() > 0 )
    {
    }
    SW_EXPECT_EQUAL( 1, fixture.count() );
    job.shutdown();
}

/**
 * @brief [ServiceBackfillJobTest] 쪽이 남으면 다음 틱에 잇고, 배포 창 때문에 다시 돌 바퀴는 다음 회차에 돈다
 * @details 변이: 배포 창을 기다리는 바퀴도 바로 이으면 창(운영 24 시간) 내내 틱마다 저장소에 쓰고, 열린 일이 늘 하나라 종료 드레인이 끝나지 않는다.
 */
SW_TEST_CASE( ServiceBackfillJobTest, WaitsForTheNextRunInsideTheRolloutWindow )
{
    constexpr Duration    kInterval = kMinute * 10;
    MemoryServiceDatabase database;
    MemoryServiceStore    store( &database );
    ServiceStoreTracker   tracker;
    tracker.linkStore( &store );
    ServiceScheduler scheduler;
    scheduler.initialize( store, 1 );
    ServiceBackfillJob job;
    SW_REQUIRE_TRUE( job.initialize( scheduler, "test.backfill", kInterval ) );

    int32      pageCount = 0;
    const auto tick      = [&]( UnixMilliseconds now )
    {
        scheduler.update( now );
        while ( store.pollCompletions() > 0 )
        {
        }
        if ( job.tryStart( tracker, now ) )
        {
            job.start( tracker, [&pageCount]( IServiceStoreConnection&, ServiceBackfillReport& outReport )
            {
                ++pageCount;
                outReport._bRan       = true;
                outReport._bPassEnded = pageCount % 2 == 0; // 한 바퀴가 두 쪽이고 배포 창은 아직이다
                return ServiceStoreResult::Ok;
            } );
        }
        while ( store.pollCompletions() > 0 )
        {
        }
    };
    for ( int32 tickIndex = 0; tickIndex < 8; ++tickIndex )
    {
        tick( kNow + Duration::fromMilliseconds( tickIndex ) );
    }
    SW_EXPECT_EQUAL( 2, pageCount );
    SW_EXPECT_TRUE( tracker.isIdle() );
    SW_EXPECT_EQUAL( 0, ServiceSchedulerTestAccess::getPendingJobCount( scheduler ) );
    for ( int32 tickIndex = 0; tickIndex < 8; ++tickIndex )
    {
        tick( kNow + kInterval + Duration::fromMilliseconds( tickIndex ) );
    }
    SW_EXPECT_EQUAL( 4, pageCount );
    job.shutdown();
}

SW_TEST_FILE_END()
