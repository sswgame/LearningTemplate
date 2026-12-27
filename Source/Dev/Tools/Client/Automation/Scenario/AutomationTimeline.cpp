#include "pch.h"

#include "Dev/Tools/Client/Automation/Scenario/AutomationTimeline.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 긴 순으로 유지하는 목록 @p inoutListEntry 에 @p entry 를 끼우고 @p keepCount 개만 남깁니다. 길이가 같으면 먼저 온 것이 앞이다. */
        template <typename TEntry>
        void insertSlowest( vector<TEntry>& inoutListEntry, TEntry entry, Duration TEntry::* pTime, size_t keepCount )
        {
            size_t insertIndex = inoutListEntry.size();
            while ( insertIndex > 0 && inoutListEntry[insertIndex - 1].*pTime < entry.*pTime )
            {
                --insertIndex;
            }
            inoutListEntry.insert( inoutListEntry.begin() + static_cast<ptrdiff_t>( insertIndex ), std::move( entry ) );
            if ( inoutListEntry.size() > keepCount )
                inoutListEntry.pop_back();
        }
    } // namespace

    AutomationTimeline::AutomationTimeline()
        : _arrSlice{}
        , _listSlowestWait{}
        , _listSlowestFrame{}
        , _listStepTypeCost{}
        , _pendingWaitFrameCount{ 0 }
        , _pendingWait{}
    {
    }

    void AutomationTimeline::recordFrame( AutomationFrameType type, Duration frameTime )
    {
        AutomationTimelineSlice& slice = _arrSlice[static_cast<uint32>( type )];
        ++slice._frameCount;
        slice._time += frameTime;
        const bool bWaiting = type == AutomationFrameType::ScheduledWait || type == AutomationFrameType::ConditionHold || type == AutomationFrameType::SimulationOnly;
        if ( bWaiting )
        {
            ++_pendingWaitFrameCount;
            _pendingWait += frameTime;
        }
    }

    void AutomationTimeline::closeWait( const string& stepType, uint32 stepNumber, uint32 frameIndex )
    {
        if ( _pendingWaitFrameCount == 0 )
            return;
        const uint32   waitedFrameCount = _pendingWaitFrameCount;
        const Duration waited           = _pendingWait;
        _pendingWaitFrameCount          = 0;
        _pendingWait                    = Duration::zero();
        // 목록은 긴 순으로 유지한다 — 가득 찼을 때 맨 끝(가장 짧은 것)보다 길지 않으면 이 대기는 버린다(단계 이름 복사도 아낀다).
        const bool bFull = _listSlowestWait.size() >= kSlowestWaitKeep;
        if ( bFull && waited <= _listSlowestWait.back()._waited )
            return;
        AutomationSlowWait wait;
        wait._stepType         = stepType;
        wait._stepNumber       = stepNumber;
        wait._frameIndex       = frameIndex;
        wait._waitedFrameCount = waitedFrameCount;
        wait._waited           = waited;
        insertSlowest( _listSlowestWait, std::move( wait ), &AutomationSlowWait::_waited, kSlowestWaitKeep );
    }

    void AutomationLogGapTracker::recordLine( const string& logID, MonotonicNanoseconds now )
    {
        closeGap( logID, now );
        _lastLogID = logID;
    }

    AutomationLogGap AutomationLogGapTracker::finishFrame( MonotonicNanoseconds now, bool bKeep )
    {
        closeGap( string_view{}, now );
        // 꺼내 옮기지 않고 비우기만 한다 — 글 버퍼가 남아 다음 프레임의 `closeGap` 이 할당하지 않는다(프레임마다 도는 길이다).
        AutomationLogGap result{};
        if ( bKeep )
            result = _longestGap;
        _longestGap._time = Duration::zero();
        _longestGap._afterLogID.clear();
        _longestGap._beforeLogID.clear();
        return result;
    }

    void AutomationLogGapTracker::closeGap( string_view beforeLogID, MonotonicNanoseconds now )
    {
        const Duration gap = now - _gapStart;
        _gapStart          = now;
        if ( gap <= _longestGap._time )
            return;
        _longestGap._time        = gap;
        _longestGap._afterLogID  = _lastLogID; // 대입은 있는 버퍼에 덮어쓴다
        _longestGap._beforeLogID = beforeLogID;
    }

    bool AutomationTimeline::isAmongSlowestFrames( Duration frameTime ) const
    {
        return _listSlowestFrame.size() < kSlowestFrameKeep || frameTime > _listSlowestFrame.back()._time;
    }

    void AutomationTimeline::recordSlowFrame( AutomationSlowFrame frame )
    {
        if ( isAmongSlowestFrames( frame._time ) )
            insertSlowest( _listSlowestFrame, std::move( frame ), &AutomationSlowFrame::_time, kSlowestFrameKeep );
    }

    void AutomationTimeline::recordStepFrame( const string& stepType, Duration frameTime )
    {
        for ( AutomationStepTypeCost& cost : _listStepTypeCost )
        {
            if ( cost._stepType == stepType )
            {
                ++cost._frameCount;
                cost._time += frameTime;
                return;
            }
        }
        _listStepTypeCost.push_back( AutomationStepTypeCost{ stepType, 1, frameTime } );
    }

    string AutomationTimeline::describe() const
    {
        static constexpr size_t   kStepTypeKeep    = 4;
        static constexpr Duration kHalfMillisecond = Duration::fromMicroseconds( 500 ); // 가장 가까운 ms 로 반올림한다
        const auto                toMilliseconds   = []( Duration time )
        { return static_cast<uint32>( ( time + kHalfMillisecond ).toMilliseconds() ); };
        StringBuilder<constant::buffer::kMax512> line;
        for ( uint32 typeIndex = 0; typeIndex < kFrameTypeCount; ++typeIndex )
        {
            const AutomationTimelineSlice& slice = _arrSlice[typeIndex];
            line.appendFormat( "%#%# %#ms/%#f", line.size() == 0 ? "" : ", ", getTypeKey( static_cast<AutomationFrameType>( typeIndex ) ), toMilliseconds( slice._time ),
                               slice._frameCount );
        }
        vector<AutomationStepTypeCost> listCost = _listStepTypeCost;
        VectorUtil::sort( listCost, []( const AutomationStepTypeCost& left, const AutomationStepTypeCost& right )
        { return left._time > right._time; } );
        line.append( "; steps" );
        for ( size_t index = 0; index < listCost.size() && index < kStepTypeKeep; ++index )
        {
            line.appendFormat( " %# %#ms/%#f", listCost[index]._stepType, toMilliseconds( listCost[index]._time ), listCost[index]._frameCount );
        }
        if ( _listSlowestWait.empty() == false )
        {
            const AutomationSlowWait& wait = _listSlowestWait.front();
            line.appendFormat( "; longest wait %#ms/%#f before %# #%#", toMilliseconds( wait._waited ), wait._waitedFrameCount, wait._stepType, wait._stepNumber );
        }
        if ( _listSlowestFrame.empty() == false )
        {
            const AutomationSlowFrame& frame = _listSlowestFrame.front();
            line.appendFormat( "; slowest frame %#ms %# %# #%# (no log for %#ms after '%#' before '%#')", toMilliseconds( frame._time ), getTypeKey( frame._type ), frame._stepType,
                               frame._stepNumber, toMilliseconds( frame._logGap._time ), frame._logGap._afterLogID, frame._logGap._beforeLogID );
        }
        return line.toString();
    }

    const utf8* AutomationTimeline::getTypeKey( AutomationFrameType type )
    {
        switch ( type )
        {
            case AutomationFrameType::Start:
                return "start";
            case AutomationFrameType::BackgroundHold:
                return "backgroundHold";
            case AutomationFrameType::ConditionHold:
                return "held";
            case AutomationFrameType::StepRan:
                return "step";
            case AutomationFrameType::ScheduledWait:
                return "scheduledWait";
            case AutomationFrameType::SimulationOnly:
                return "simulationOnly";
            case AutomationFrameType::Count:
                break;
        }
        return "";
    }
} // namespace sw
