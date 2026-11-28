#include "pch.h"

#include "Engine/Automation/Scenario/AutomationFrameStats.h"

#include "Core/Algorithm/SampleStatistics.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Serialization/JSON/JSONWriter.h"

#include <algorithm>

namespace sw
{
    AutomationFrameStats::AutomationFrameStats()
        : _listFrameMilliseconds{}
        , _lastFrameEndNanoseconds{ 0 }
        , _bRecording{ SW_FALSE }
    {
    }

    void AutomationFrameStats::begin()
    {
        _listFrameMilliseconds.clear();
        _lastFrameEndNanoseconds = MonotonicClock::nowNanoseconds();
        _bRecording              = SW_TRUE;
    }

    bool AutomationFrameStats::end( FrameStatsSummary& outSummary )
    {
        if ( _bRecording == false )
            return false;
        _bRecording = SW_FALSE;
        outSummary  = summarize( std::move( _listFrameMilliseconds ) );
        _listFrameMilliseconds.clear();
        return true;
    }

    void AutomationFrameStats::onFrameEnd()
    {
        if ( _bRecording == false )
            return;
        const int64 now = MonotonicClock::nowNanoseconds();
        _listFrameMilliseconds.push_back( static_cast<float64>( now - _lastFrameEndNanoseconds ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond ) );
        _lastFrameEndNanoseconds = now;
    }

    FrameStatsSummary AutomationFrameStats::summarize( vector<float64> listMilliseconds )
    {
        FrameStatsSummary summary;
        if ( listMilliseconds.empty() )
            return summary;
        VectorUtil::sort( listMilliseconds );
        const size_t count = listMilliseconds.size();
        float64      total = 0.0;
        for ( const float64 milliseconds : listMilliseconds )
        {
            total += milliseconds;
        }
        // 빈 표본은 위에서 돌아갔다 — 백분위는 늘 있다.
        const auto percentile = [&listMilliseconds]( uint32 percent )
        { return *SampleStatistics::findNearestRankPercentile( listMilliseconds, percent ); };
        summary._frameCount             = static_cast<uint32>( count );
        summary._averageMilliseconds    = total / static_cast<float64>( count );
        summary._minMilliseconds        = listMilliseconds.front();
        summary._maxMilliseconds        = listMilliseconds.back();
        summary._p50Milliseconds        = percentile( SampleStatistics::kPercentMedian );
        summary._p95Milliseconds        = percentile( SampleStatistics::kPercentHigh );
        summary._p99Milliseconds        = percentile( SampleStatistics::kPercentTail );
        summary._averageFramesPerSecond = summary._averageMilliseconds > 0.0 ? static_cast<float64>( constant::time::kMillisecondsPerSecond ) / summary._averageMilliseconds : 0.0;
        return summary;
    }

    string AutomationFrameStats::toJSON( const FrameStatsSummary& summary, string_view scenarioName )
    {
        string     json;
        JSONWriter writer{ json, 2 };
        writer.beginObject();
        writer.key( "file" );
        writer.valueString( scenarioName );
        writer.key( "frames" );
        writer.valueUint( summary._frameCount );
        writer.key( "averageMs" );
        writer.valueFloat( summary._averageMilliseconds );
        writer.key( "minMs" );
        writer.valueFloat( summary._minMilliseconds );
        writer.key( "maxMs" );
        writer.valueFloat( summary._maxMilliseconds );
        writer.key( "p50Ms" );
        writer.valueFloat( summary._p50Milliseconds );
        writer.key( "p95Ms" );
        writer.valueFloat( summary._p95Milliseconds );
        writer.key( "p99Ms" );
        writer.valueFloat( summary._p99Milliseconds );
        writer.key( "averageFps" );
        writer.valueFloat( summary._averageFramesPerSecond );
        writer.endObject();
        return json;
    }
} // namespace sw
