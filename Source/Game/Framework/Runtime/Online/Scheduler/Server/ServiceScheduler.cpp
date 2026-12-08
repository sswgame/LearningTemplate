#include "pch.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"

#include "Core/Base/Constants.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 일정 차지(`service_schedule`) 키 `<작업 id>/<회차 시각 16진>` 입니다. 회차마다 한 서버만 차지한다. 작업 id 는 접두로 열거하지 않아 '/' 를 담아도 되는 경로 칸이다. */
        struct ServiceScheduleRunKeyShape
        {
            static constexpr const utf8* kLayout = "%p/%t";
        };
        using ServiceScheduleRunKey = ServiceKey<ServiceScheduleRunKeyShape>;

        struct ServiceSchedulerInternal
        {
            static constexpr Duration                kMinute         = Duration::fromSeconds( constant::time::kSecondsPerMinute );
            static constexpr Duration                kDay            = Duration::fromSeconds( constant::time::kSecondsPerDay );
            static constexpr int64                   kDaysPerWeek    = 7;
            static constexpr int64                   kEpochWeekday   = 3; ///< 1970-01-01 은 목요일(ISO 월요일 = 0)
            static constexpr int32                   kMaxJobIDSize   = 128;
            static constexpr ServiceScheduleRunState kStateRunning   = ServiceScheduleRunState::Running;
            static constexpr ServiceScheduleRunState kStateSucceeded = ServiceScheduleRunState::Succeeded;
            static constexpr ServiceScheduleRunState kStateFailed    = ServiceScheduleRunState::Failed;

            using RunRecord = ServiceScheduleRunRecord;

            [[nodiscard]] static bool decode( const ServiceRecord& raw, RunRecord& outRecord ) { return ServiceScheduler::getTable().decode( raw, outRecord ); }

            static const ServiceIndexTable& getExpiryTable()
            {
                static const ServiceIndexTable s_table{ "service_schedule_expiry" };
                return s_table;
            }

            /** @brief 차지 레코드의 기준 시각입니다 — 시작과 끝 중 늦은 쪽(끝나지 않은 레코드는 시작). */
            static UnixMilliseconds computeRunTime( const RunRecord& record ) { return record._end > record._start ? record._end : record._start; }

            /** @brief 차지 레코드를 쓰고 그 기준 시각의 TTL 색인 줄을 함께 넣습니다. 차지 · 끝 쓰기가 모두 이 함수를 지난다 — 끝을 적으면 늦은 줄이 하나 더 생긴다. */
            static void stageRun( ServiceTransaction& inoutTransaction, string_view key, const RunRecord& record, uint64 expectedVersion )
            {
                inoutTransaction.put( ServiceScheduler::getTable(), key, record, expectedVersion );
                inoutTransaction.put( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( computeRunTime( record ), key ), ServiceRecord::kAnyVersion );
            }

            [[nodiscard]] static bool readRunTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                RunRecord run;
                if ( decode( record, run ) == false )
                    return false;
                outTime = computeRunTime( run );
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ServiceScheduler::ClaimReport ServiceScheduler::claimOccurrence( IServiceStoreConnection& connection, const string& jobID, UnixMilliseconds occurrence, uint64 serverID,
                                                                     UnixMilliseconds now, Duration lease )
    {
        ClaimReport                 attempt;
        const ServiceScheduleRunKey key{ jobID, occurrence };
        ServiceRecord               record;
        const ServiceStoreResult    readResult = connection.readRecord( getTable(), key.view(), record );
        if ( readResult != ServiceStoreResult::Ok && readResult != ServiceStoreResult::NotFound )
            return attempt;
        uint64 expectedVersion = ServiceRecord::kAbsentVersion;
        if ( readResult == ServiceStoreResult::Ok )
        {
            ServiceSchedulerInternal::RunRecord existing;
            if ( ServiceSchedulerInternal::decode( record, existing ) == false )
                return attempt; // 깨진 레코드 — 다시 보지 않으면 영영 안 돈다. 운영이 고칠 때까지 다시 해 본다
            if ( existing._state != ServiceSchedulerInternal::kStateRunning )
            {
                attempt._result = ClaimResult::Finished;
                return attempt;
            }
            const UnixMilliseconds leaseEnd = existing._start + lease;
            if ( now < leaseEnd )
            {
                attempt._result  = ClaimResult::Busy;
                attempt._retryAt = leaseEnd;
                return attempt;
            }
            expectedVersion = record._version; // 임대가 지났다 — 이어받는다
        }
        ServiceSchedulerInternal::RunRecord claim;
        claim._serverID = serverID;
        claim._start    = now;
        ServiceTransaction transaction;
        ServiceSchedulerInternal::stageRun( transaction, key.view(), claim, expectedVersion );
        ServiceCommitInfo        info;
        const ServiceStoreResult commitResult = ServiceCommitRunner::commitOnce( connection, transaction, &info );
        if ( commitResult == ServiceStoreResult::Ok )
        {
            attempt._result   = ClaimResult::Claimed;
            attempt._runToken = info._commitVersion;
            return attempt;
        }
        if ( commitResult == ServiceStoreResult::Conflict )
        {
            attempt._result  = ClaimResult::Busy; // 같은 순간 다른 서버가 차지했다
            attempt._retryAt = now + lease;
        }
        return attempt;
    }

    ServiceStoreResult ServiceScheduler::writeFinish( IServiceStoreConnection& connection, const ScheduledRun& run, uint64 serverID, bool bSucceeded, UnixMilliseconds now )
    {
        ServiceSchedulerInternal::RunRecord finished;
        finished._serverID = serverID;
        finished._start    = now;
        finished._end      = now;
        finished._state    = bSucceeded ? ServiceSchedulerInternal::kStateSucceeded : ServiceSchedulerInternal::kStateFailed;
        ServiceTransaction transaction;
        ServiceSchedulerInternal::stageRun( transaction, ServiceScheduleRunKey{ run._jobID, run._occurrence }.view(), finished, run._runToken );
        return ServiceCommitRunner::commitOnce( connection, transaction );
    }
} // namespace sw

namespace sw
{
    ServiceScheduler::ServiceScheduler()
        : _listJob{}
        , _serverID{ 0 }
        , _lastTickMs{ 0 }
        , _runTTL{}
        , _store{}
    {
    }

    ServiceScheduler::~ServiceScheduler()
    {
        shutdown();
    }

    void ServiceScheduler::initialize( ServiceStore& store, uint64 serverID )
    {
        _store.linkStore( &store );
        _serverID = serverID;
        _listJob.clear();
    }

    void ServiceScheduler::shutdown()
    {
        _listJob.clear();
        _store.linkStore( nullptr );
    }

    ServiceTTLRule ServiceScheduler::makeRunTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table           = getTable();
        rule._ttlIndexTable   = ServiceSchedulerInternal::getExpiryTable();
        rule._expireAfter     = expireAfter;
        rule._pfnReadTime     = &ServiceSchedulerInternal::readRunTimeMs;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&ServiceSchedulerInternal::readRunTimeMs>();
        rule._backfillVersion = 0;
        return rule;
    }

    bool ServiceScheduler::registerJob( const ScheduleDef& definition, const ScheduledJobFunction& function )
    {
        if ( function.isBound() == false || isValidDefinition( definition ) == false )
        {
            SW_LOG_WARNING_ID( "ServiceScheduler.IgnoredScheduledJobInvalid", "Ignored scheduled job '%#' — invalid schedule or no handler", definition._jobID );
            return false;
        }
        const bool bWindowOutlivesRecord = definition._kind == ScheduleKind::Window && _runTTL > Duration::zero() && definition._windowEnd - definition._windowStart >= _runTTL;
        if ( bWindowOutlivesRecord )
        {
            // 구간이 열린 채 차지 레코드가 TTL 로 지워지면 같은 구간을 다시 돈다 - 구간은 레코드 수명보다 짧아야 한다
            SW_LOG_ERROR_ID( "ServiceScheduler.WindowOutlivesRunRecord", "Scheduled job '%#' has a window longer than the run record TTL (%# ms) - raise _scheduleRunTTL", definition._jobID, _runTTL.toMilliseconds() );
            return false;
        }
        Job& job        = _listJob.emplace_back();
        job._definition = definition;
        job._function   = function;
        return true;
    }

    void ServiceScheduler::update( UnixMilliseconds now )
    {
        if ( _store.hasStore() == false )
            return;
        _lastTickMs = now;
        for ( size_t jobIndex = 0; jobIndex < _listJob.size(); ++jobIndex )
        {
            Job& job = _listJob[jobIndex];
            if ( job._bClaimPending == SW_TRUE )
                continue;
            const optional<UnixMilliseconds> latest = computeLatestOccurrence( job._definition, now );
            if ( latest.has_value() == false || *latest <= job._handledOccurrence )
                continue;
            const UnixMilliseconds occurrence    = *latest;
            const bool             bWaitingRetry = job._retryOccurrence == occurrence && now < job._retryAt;
            if ( bWaitingRetry )
                continue;
            job._bClaimPending = SW_TRUE;
            _store.submit( [jobID = job._definition._jobID, occurrence, serverID = _serverID, now = now, lease = job._definition._lease]( IServiceStoreConnection& connection )
            { return claimOccurrence( connection, jobID, occurrence, serverID, now, lease ); },
                           [this, jobIndex, occurrence]( const ClaimReport& attempt )
            { onClaimCompleted( jobIndex, occurrence, attempt._result, attempt._runToken, attempt._retryAt ); } );
        }
    }

    void ServiceScheduler::completeRun( const ScheduledRun& run, bool bSucceeded )
    {
        if ( _store.hasStore() == false )
            return;
        _store.submit( [run, serverID = _serverID, bSucceeded, now = _lastTickMs]( IServiceStoreConnection& connection )
        { return writeFinish( connection, run, serverID, bSucceeded, now ); },
                       [jobID = run._jobID]( ServiceStoreResult result, ServiceStoreCompletion completion )
        {
            if ( result != ServiceStoreResult::Ok && completion.isCancelled() == false ) // 종료 때문에 취소된 일은 경고하지 않는다
                SW_LOG_WARNING_ID( "ServiceScheduler.CouldNotRecordEnd", "Could not record the end of scheduled run '%#' (another server took it over or the store is unavailable)", jobID );
        } );
    }

    optional<UnixMilliseconds> ServiceScheduler::computeLatestOccurrence( const ScheduleDef& definition, UnixMilliseconds now )
    {
        const UnixMilliseconds kEpoch{ 0 };
        if ( now < kEpoch )
            return nullopt;
        const Duration         minuteOffset = ServiceSchedulerInternal::kMinute * definition._minuteOfDay;
        const int64            dayIndex     = CalendarDate::floorDivide( now.count(), ServiceSchedulerInternal::kDay.toMilliseconds() ); // 날짜 칸은 정수 나눗셈이다
        const UnixMilliseconds dayStart     = kEpoch + ServiceSchedulerInternal::kDay * dayIndex;
        UnixMilliseconds       occurrence   = kEpoch;
        switch ( definition._kind )
        {
            case ScheduleKind::Daily:
            {
                occurrence = dayStart + minuteOffset;
                if ( occurrence > now )
                    occurrence = occurrence - ServiceSchedulerInternal::kDay;
                break;
            }
            case ScheduleKind::Weekly:
            {
                const int64 weekday   = ( dayIndex + ServiceSchedulerInternal::kEpochWeekday ) % ServiceSchedulerInternal::kDaysPerWeek;
                const int64 daysSince = ( weekday - definition._dayOfWeek + ServiceSchedulerInternal::kDaysPerWeek ) % ServiceSchedulerInternal::kDaysPerWeek;
                occurrence            = dayStart - ServiceSchedulerInternal::kDay * daysSince + minuteOffset;
                if ( occurrence > now )
                    occurrence = occurrence - ServiceSchedulerInternal::kDay * ServiceSchedulerInternal::kDaysPerWeek;
                break;
            }
            case ScheduleKind::Window:
            {
                if ( now < definition._windowStart || definition._windowEnd <= now )
                    return nullopt;
                occurrence = definition._windowStart;
                break;
            }
            case ScheduleKind::Interval:
            {
                const int64 intervalMs = definition._interval.toMilliseconds(); // 회차 시각이 정수 밀리초라 그 단위로 나눈다
                occurrence             = UnixMilliseconds{ CalendarDate::floorDivide( now.count(), intervalMs ) * intervalMs };
                break;
            }
        }
        if ( occurrence < kEpoch )
            return nullopt; // 유닉스 시각 0 앞의 회차는 없다
        return occurrence;
    }

    bool ServiceScheduler::isValidDefinition( const ScheduleDef& definition )
    {
        const bool bInvalidJobDefinition = StringUtil::isTokenText( definition._jobID, ServiceSchedulerInternal::kMaxJobIDSize, "_." ) == false || definition._lease <= Duration::zero();
        if ( bInvalidJobDefinition )
            return false;
        switch ( definition._kind )
        {
            case ScheduleKind::Daily:
                return 0 <= definition._minuteOfDay && definition._minuteOfDay < constant::time::kMinutesPerDay;
            case ScheduleKind::Weekly:
                return 0 <= definition._minuteOfDay && definition._minuteOfDay < constant::time::kMinutesPerDay && 0 <= definition._dayOfWeek && definition._dayOfWeek < 7;
            case ScheduleKind::Window:
                return 0 <= definition._windowStart.count() && definition._windowStart < definition._windowEnd;
            case ScheduleKind::Interval:
                return definition._interval >= ServiceSchedulerInternal::kMinute;
        }
        return false;
    }

    const ServiceRecordTable<ServiceScheduleRunRecord>& ServiceScheduler::getTable()
    {
        static const ServiceRecordTable<ServiceScheduleRunRecord> s_table{ "service_schedule" };
        return s_table;
    }

    void ServiceScheduler::onClaimCompleted( size_t jobIndex, UnixMilliseconds occurrence, ClaimResult serviceResult, uint64 runToken, UnixMilliseconds retryAt )
    {
        if ( jobIndex >= _listJob.size() )
            return; // 종료한 뒤에 회수한 일
        Job& job           = _listJob[jobIndex];
        job._bClaimPending = SW_FALSE;
        if ( serviceResult != ClaimResult::Retry )
            job._retryBackoff.reset();
        switch ( serviceResult )
        {
            case ClaimResult::Claimed:
            {
                job._handledOccurrence = occurrence;
                ScheduledRun run;
                run._jobID      = job._definition._jobID;
                run._occurrence = occurrence;
                run._runToken   = runToken;
                job._function( run );
                break;
            }
            case ClaimResult::Finished:
            {
                job._handledOccurrence = occurrence;
                break;
            }
            case ClaimResult::Busy:
            {
                job._retryOccurrence = occurrence;
                job._retryAt         = retryAt;
                break;
            }
            case ClaimResult::Retry:
            {
                job._retryOccurrence = occurrence;
                job._retryAt         = _lastTickMs + job._retryBackoff.takeDelay( kMaxRetryDelay ); // 서버마다 지터가 달라 살아난 저장소에 같은 순간 몰리지 않는다
                break;
            }
        }
    }
} // namespace sw
