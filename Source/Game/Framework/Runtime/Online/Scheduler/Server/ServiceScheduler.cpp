#include "pch.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"

#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    /** @brief 차지 일이 완료로 넘기는 값입니다. */
    struct ServiceScheduler::ClaimReport
    {
        uint64           _runToken{ 0 };
        UnixMilliseconds _retryAt{}; ///< Busy 일 때만 — 다른 서버의 임대가 끝나는 시각이다
        ClaimResult      _result{ ClaimResult::Retry };
    };

    namespace
    {
        /** @brief 일정 차지(`service_schedule`) 키 `<작업 id>/<회차 시각 16진>` 입니다. 회차마다 한 서버만 차지한다. 작업 id 는 접두로 열거하지 않아 '/' 를 담아도 되는 경로 칸이다. */
        constexpr utf8 kServiceScheduleRunKeyLayout[] = "%p/%t";
        using ServiceScheduleRunKey                   = ServiceKey<kServiceScheduleRunKeyLayout>;

        struct ServiceSchedulerInternal
        {
            static constexpr Duration kMinute       = Duration::fromSeconds( constant::time::kSecondsPerMinute );
            static constexpr Duration kDay          = Duration::fromSeconds( constant::time::kSecondsPerDay );
            static constexpr int64    kDaysPerWeek  = 7;
            static constexpr int64    kEpochWeekday = 3; ///< 1970-01-01 은 목요일(ISO 월요일 = 0)
            static constexpr int32    kMaxJobIDSize = 128;

            static const ServiceIndexTable& getExpiryTable()
            {
                static const ServiceIndexTable s_table{ "service_schedule_expiry" };
                return s_table;
            }

            /** @brief 차지 레코드의 기준 시각입니다 — 시작과 끝 중 늦은 쪽(끝나지 않은 레코드는 시작). */
            static UnixMilliseconds computeRunTime( const ServiceScheduleRunRecord& record ) { return record._end > record._start ? record._end : record._start; }

            /** @brief 차지 레코드를 쓰고 그 기준 시각의 TTL 색인 줄을 함께 넣습니다. 차지 · 끝 쓰기가 모두 이 함수를 지난다 — 끝을 적으면 늦은 줄이 하나 더 생긴다. */
            static void stageRun( ServiceTransaction& inoutTransaction, string_view key, const ServiceScheduleRunRecord& record, uint64 expectedVersion )
            {
                inoutTransaction.put( ServiceScheduler::getTable(), key, record, expectedVersion );
                inoutTransaction.put( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( computeRunTime( record ), key ), ServiceRecord::kAnyVersion );
            }

            [[nodiscard]] static bool readRunTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                ServiceScheduleRunRecord run;
                if ( ServiceScheduler::getTable().decode( record, run ) == false )
                    return false;
                outTime = computeRunTime( run );
                return true;
            }
        };

        struct ScheduleTypeRow
        {
            bool ( *_isValid )( const ServiceScheduler::ScheduleDef& definition );
            optional<UnixMilliseconds> ( *_findOccurrence )( const ServiceScheduler::ScheduleDef& definition, UnixMilliseconds now );
        };

        struct ScheduleTypeOps
        {
            /** @brief 일정 종류 하나의 검증(`isValid`)과 회차 계산(`findOccurrence`, `now >= 유닉스 시각 0` 에서 부른다)입니다. 종류를 더하면 아래에 특수화 하나를 더한다. */
            template <ScheduleType kType>
            struct Of;

            using Internal = ServiceSchedulerInternal;

            static int64            computeDayIndex( UnixMilliseconds now ) { return MathUtil::floorDivide( now.count(), Internal::kDay.toMilliseconds() ); } // 날짜 칸은 정수 나눗셈이다
            static UnixMilliseconds computeDayStart( int64 dayIndex ) { return UnixMilliseconds{ 0 } + Internal::kDay * dayIndex; }
        };

        template <>
        struct ScheduleTypeOps::Of<ScheduleType::Daily> : ScheduleTypeOps
        {
            static bool isValid( const ServiceScheduler::ScheduleDef& definition ) { return 0 <= definition._minuteOfDay && definition._minuteOfDay < constant::time::kMinutesPerDay; }

            static optional<UnixMilliseconds> findOccurrence( const ServiceScheduler::ScheduleDef& definition, UnixMilliseconds now )
            {
                const UnixMilliseconds occurrence = computeDayStart( computeDayIndex( now ) ) + Internal::kMinute * definition._minuteOfDay;
                return occurrence > now ? occurrence - Internal::kDay : occurrence;
            }
        };

        template <>
        struct ScheduleTypeOps::Of<ScheduleType::Weekly> : ScheduleTypeOps
        {
            static bool isValid( const ServiceScheduler::ScheduleDef& definition ) { return Of<ScheduleType::Daily>::isValid( definition ) && 0 <= definition._dayOfWeek && definition._dayOfWeek < Internal::kDaysPerWeek; }

            static optional<UnixMilliseconds> findOccurrence( const ServiceScheduler::ScheduleDef& definition, UnixMilliseconds now )
            {
                const int64            dayIndex   = computeDayIndex( now );
                const int64            weekday    = ( dayIndex + Internal::kEpochWeekday ) % Internal::kDaysPerWeek;
                const int64            daysSince  = ( weekday - definition._dayOfWeek + Internal::kDaysPerWeek ) % Internal::kDaysPerWeek;
                const UnixMilliseconds occurrence = computeDayStart( dayIndex ) - Internal::kDay * daysSince + Internal::kMinute * definition._minuteOfDay;
                return occurrence > now ? occurrence - Internal::kDay * Internal::kDaysPerWeek : occurrence;
            }
        };

        template <>
        struct ScheduleTypeOps::Of<ScheduleType::Window> : ScheduleTypeOps
        {
            static bool isValid( const ServiceScheduler::ScheduleDef& definition ) { return 0 <= definition._windowStart.count() && definition._windowStart < definition._windowEnd; }

            static optional<UnixMilliseconds> findOccurrence( const ServiceScheduler::ScheduleDef& definition, UnixMilliseconds now )
            {
                if ( now < definition._windowStart || definition._windowEnd <= now )
                    return nullopt;
                return definition._windowStart;
            }
        };

        template <>
        struct ScheduleTypeOps::Of<ScheduleType::Interval> : ScheduleTypeOps
        {
            static bool isValid( const ServiceScheduler::ScheduleDef& definition ) { return definition._interval >= Internal::kMinute; }

            static optional<UnixMilliseconds> findOccurrence( const ServiceScheduler::ScheduleDef& definition, UnixMilliseconds now )
            {
                const int64 intervalMs = definition._interval.toMilliseconds(); // 회차 시각이 정수 밀리초라 그 단위로 나눈다
                return UnixMilliseconds{ MathUtil::floorDivide( now.count(), intervalMs ) * intervalMs };
            }
        };

        constexpr auto kArrScheduleTypeRow = EnumArray<ScheduleType, ScheduleTypeRow>::makeEach( []( auto key )
        { return ScheduleTypeRow{ &ScheduleTypeOps::Of<decltype( key )::value>::isValid, &ScheduleTypeOps::Of<decltype( key )::value>::findOccurrence }; } );
    } // namespace

    ServiceScheduler::ClaimReport ServiceScheduler::claimOccurrence( IServiceStoreConnection& connection, const string& jobID, UnixMilliseconds occurrence, uint64 serverID,
                                                                     UnixMilliseconds now, Duration lease )
    {
        ClaimReport                 attempt;
        const ServiceScheduleRunKey key{ jobID, occurrence };
        ServiceRecord               record;
        const ServiceStoreResult    readResult = connection.readRecord( getTable(), key.view(), record );
        if ( ServiceStoreResultInfo::isReadAnswered( readResult ) == false )
            return attempt;
        uint64                   expectedVersion = ServiceRecord::kAbsentVersion;
        ServiceScheduleRunRecord claim; // 이어받으면 읽은 레코드를 고쳐 쓴다 — 새 빌드가 더한 모르는 칸을 지우지 않는다
        if ( readResult == ServiceStoreResult::Ok )
        {
            if ( getTable().decode( record, claim ) == false )
                return attempt; // 깨진 레코드 — 다시 보지 않으면 영영 안 돈다. 운영이 고칠 때까지 다시 해 본다
            if ( claim._state != RunState::Running )
            {
                attempt._result = ClaimResult::Finished;
                return attempt;
            }
            const UnixMilliseconds leaseEnd = claim._start + lease;
            if ( now < leaseEnd )
            {
                attempt._result  = ClaimResult::Busy;
                attempt._retryAt = leaseEnd;
                return attempt;
            }
            expectedVersion = record._version; // 임대가 지났다 — 이어받는다
        }
        claim._serverID = serverID;
        claim._start    = now;
        ServiceTransaction transaction;
        ServiceSchedulerInternal::stageRun( transaction, key.view(), claim, expectedVersion );
        ServiceCommitResult      info;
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
        // 차지한 레코드를 고쳐 쓴다. 차지 시작 시각과 새 빌드가 더한 모르는 칸이 남는다.
        const ServiceScheduleRunKey key{ run._jobID, run._occurrence };
        ServiceRecord               record;
        const ServiceStoreResult    readResult = connection.readRecord( getTable(), key.view(), record );
        if ( readResult != ServiceStoreResult::Ok )
            return readResult;
        if ( record._version != run._runToken )
            return ServiceStoreResult::Conflict; // 다른 서버가 이어받았다 — 쓰기의 기대 버전도 같은 판정을 낸다
        ServiceScheduleRunRecord finished;
        if ( getTable().decode( record, finished ) == false )
            return ServiceStoreResult::Corrupt;
        finished._serverID = serverID;
        finished._end      = now;
        finished._state    = bSucceeded ? RunState::Succeeded : RunState::Failed;
        ServiceTransaction transaction;
        ServiceSchedulerInternal::stageRun( transaction, key.view(), finished, run._runToken );
        return ServiceCommitRunner::commitOnce( connection, transaction );
    }

    ServiceScheduler::ServiceScheduler()
        : _listJob{}
        , _serverID{ 0 }
        , _lastUpdateMs{ 0 }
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
        const bool bWindowOutlivesRecord = definition._type == ScheduleType::Window && _runTTL > Duration::zero() && definition._windowEnd - definition._windowStart >= _runTTL;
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
        _lastUpdateMs = now;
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
        _store.submit( [run, serverID = _serverID, bSucceeded, now = _lastUpdateMs]( IServiceStoreConnection& connection )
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
        if ( definition._type >= ScheduleType::Count )
            return nullopt;
        const optional<UnixMilliseconds> occurrence = kArrScheduleTypeRow[definition._type]._findOccurrence( definition, now );
        if ( occurrence.has_value() && occurrence.value() < kEpoch )
            return nullopt; // 유닉스 시각 0 앞의 회차는 없다
        return occurrence;
    }

    bool ServiceScheduler::isValidDefinition( const ScheduleDef& definition )
    {
        const bool bInvalidJobDefinition = StringUtil::isTokenText( definition._jobID, ServiceSchedulerInternal::kMaxJobIDSize, "_." ) == false || definition._lease <= Duration::zero();
        if ( bInvalidJobDefinition )
            return false;
        return definition._type < ScheduleType::Count && kArrScheduleTypeRow[definition._type]._isValid( definition );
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
                job._retryAt         = _lastUpdateMs + job._retryBackoff.takeDelay( kMaxRetryDelay ); // 서버마다 지터가 달라 살아난 저장소에 같은 순간 몰리지 않는다
                break;
            }
        }
    }
} // namespace sw
