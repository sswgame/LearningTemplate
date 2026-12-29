#include "pch.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceBackfillJob.h"

#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"

namespace sw
{
    ServiceBackfillJob::ServiceBackfillJob()
        : _job{}
        , _pScheduler{ nullptr }
        , _pJobID{ "" }
        , _bDone{ SW_FALSE }
    {
    }

    bool ServiceBackfillJob::initialize( ServiceScheduler& scheduler, const utf8* pJobID, Duration interval )
    {
        ServiceScheduler::ScheduleDef schedule;
        schedule._jobID    = pJobID;
        schedule._type     = ScheduleType::Interval;
        schedule._interval = interval;
        if ( scheduler.registerJob( schedule, SW_DELEGATE_METHOD( ScheduledJobFunction, &ServiceBackfillJob::onScheduledRun, this ) ) == false )
        {
            SW_LOG_ERROR_ID( "ServiceBackfillJob.NotScheduled", "the backfill job '%#' could not be scheduled", pJobID );
            return false;
        }
        _pScheduler = &scheduler;
        _pJobID     = pJobID;
        return true;
    }

    void ServiceBackfillJob::shutdown()
    {
        _job.finish();
    }

    bool ServiceBackfillJob::tryStart( const ServiceStoreTracker& store, UnixMilliseconds now )
    {
        return _pScheduler != nullptr && store.hasStore() && _job.tryStart( now );
    }

    void ServiceBackfillJob::onScheduledRun( const ScheduledRun& run )
    {
        if ( _bDone == SW_TRUE )
        {
            _pScheduler->completeRun( run, true );
            return;
        }
        _job.holdRun( run );
    }

    void ServiceBackfillJob::complete( ServiceStoreResult result, const ServiceBackfillReport& report, ServiceStoreCompletion completion )
    {
        _job.finish();
        const bool bPageLeft = report._bDone == false && report.isWaitingForRollout() == false;
        if ( result == ServiceStoreResult::Ok && bPageLeft )
        {
            _job.request(); // 쪽 하나를 돌았다. 같은 회차를 들고 다음 틱에 잇는다
            return;
        }
        if ( report._bDone )
            _bDone = SW_TRUE;
        if ( result != ServiceStoreResult::Ok && completion.isCancelled() == false ) // 종료 때문에 취소된 일은 경고하지 않는다
        {
            SW_LOG_WARNING_ID( "ServiceBackfillJob.Stopped", "the backfill job '%#' stopped (store result %#) - the next scheduled run continues", _pJobID,
                               static_cast<int32>( result ) );
        }
        ScheduledRun run;
        if ( _job.takeHeldRun( run ) && _pScheduler != nullptr )
            _pScheduler->completeRun( run, result == ServiceStoreResult::Ok );
    }
} // namespace sw
