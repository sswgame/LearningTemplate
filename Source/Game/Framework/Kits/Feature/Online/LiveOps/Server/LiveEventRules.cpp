#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/LiveOps/Server/LiveEventRules.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Online/Config/Server/RemoteConfig.h"
#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"
#include "Game/Framework/Runtime/Online/Scheduler/Server/ServiceScheduler.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        ScheduleDef makeSchedule( const LiveEventDef& definition )
        {
            ScheduleDef schedule;
            schedule._jobID       = definition._eventID;
            schedule._kind        = definition._recurrence == LiveEventRecurrence::Daily ? ScheduleKind::Daily : ScheduleKind::Weekly;
            schedule._minuteOfDay = definition._activeMinuteOfDay;
            schedule._dayOfWeek   = definition._activeDayOfWeek;
            return schedule;
        }
    } // namespace
} // namespace sw

namespace sw
{
    bool LiveEventRules::findOpenWindow( const LiveEventDef& definition, UnixMilliseconds now, UnixMilliseconds& outWindowStart, UnixMilliseconds& outWindowEnd )
    {
        if ( now < definition._start || now >= definition._end )
            return false;
        if ( definition._recurrence == LiveEventRecurrence::Once )
        {
            outWindowStart = definition._start;
            outWindowEnd   = definition._end;
            return true;
        }
        const optional<UnixMilliseconds> latest = ServiceScheduler::computeLatestOccurrence( makeSchedule( definition ), now );
        if ( latest.has_value() == false )
            return false;
        const UnixMilliseconds occurrence    = *latest;
        const UnixMilliseconds occurrenceEnd = occurrence + definition._activeDurationMs;
        if ( now >= occurrenceEnd )
            return false;
        outWindowStart = occurrence < definition._start ? definition._start : occurrence;
        outWindowEnd   = occurrenceEnd < definition._end ? occurrenceEnd : definition._end;
        return true;
    }

    bool LiveEventRules::isAudienceMatch( const LiveEventDef& definition, AccountID accountID, string_view region, uint32 buildVersion )
    {
        if ( buildVersion < definition._minBuildVersion )
            return false;
        if ( definition._listRegion.empty() == false && VectorUtil::contains( definition._listRegion, region ) == false )
            return false;
        if ( definition._rolloutBasisPoints >= RemoteConfigValue::kFullRolloutPoints )
            return true;
        return RemoteConfig::computeRolloutBucket( definition._eventID, accountID ) < definition._rolloutBasisPoints;
    }

    bool LiveEventRules::isValid( const LiveEventDef& definition )
    {
        const bool bIDOk     = LiveOpsLimit::isValidKey( definition._eventID, LiveOpsLimit::kMaxIDSize ) && definition._kind.size() <= static_cast<size_t>( LiveOpsLimit::kMaxKindSize );
        const bool bTimeOk   = definition._end > definition._start;
        const bool bRepeatOk = definition._recurrence == LiveEventRecurrence::Once ||
                               ( definition._activeDurationMs > Duration::zero() && ServiceScheduler::isValidDefinition( makeSchedule( definition ) ) );
        const bool bRolloutOk = 0 <= definition._rolloutBasisPoints && definition._rolloutBasisPoints <= RemoteConfigValue::kFullRolloutPoints;
        const bool bCountOk   = static_cast<int32>( definition._listParameter.size() ) <= LiveOpsLimit::kMaxParameterCount &&
                              static_cast<int32>( definition._listRegion.size() ) <= LiveOpsLimit::kMaxRegionCount;
        const bool bInvalidEvent = bIDOk == false || bTimeOk == false || bRepeatOk == false || bRolloutOk == false || bCountOk == false ||
                                   definition._recurrence >= LiveEventRecurrence::Count;
        if ( bInvalidEvent )
            return false;
        for ( const LiveEventParameter& parameter : definition._listParameter )
        {
            if ( LiveOpsLimit::isValidKey( parameter._key, LiveOpsLimit::kMaxParameterKey ) == false ||
                 parameter._value.size() > static_cast<size_t>( LiveOpsLimit::kMaxParameterValue ) )
                return false;
        }
        for ( const string& region : definition._listRegion )
        {
            if ( ServerRecord::isValidName( region ) == false )
                return false;
        }
        return true;
    }
} // namespace sw
