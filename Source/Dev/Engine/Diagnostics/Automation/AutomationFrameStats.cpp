#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationFrameStats.h"

#include "Core/Algorithm/SampleStats.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/Time/MonotonicClock.h"

#include <algorithm>

namespace sw
{
    AutomationFrameStats::AutomationFrameStats()
        : _frameMillisecondsList{}
        , _lastFrameEnd{}
        , _bRecording{ SW_FALSE }
    {
    }

    void AutomationFrameStats::begin()
    {
        _frameMillisecondsList.clear();
        _lastFrameEnd = MonotonicClock::now();
        _bRecording   = SW_TRUE;
    }

    bool AutomationFrameStats::end( FrameStatsSummary& outSummary )
    {
        if ( _bRecording == false )
            return false;
        _bRecording = SW_FALSE;
        outSummary  = summarize( std::move( _frameMillisecondsList ) );
        _frameMillisecondsList.clear();
        return true;
    }

    void AutomationFrameStats::onFrameEnd()
    {
        if ( _bRecording == false )
            return;
        const MonotonicNanoseconds now = MonotonicClock::now();
        _frameMillisecondsList.push_back( ( now - _lastFrameEnd ).toSeconds() * static_cast<float64>( constant::time::kMillisecondsPerSecond ) );
        _lastFrameEnd = now;
    }

    FrameStatsSummary AutomationFrameStats::summarize( vector<float64> millisecondList )
    {
        FrameStatsSummary summary;
        if ( millisecondList.empty() )
            return summary;
        VectorUtil::sort( millisecondList );
        const size_t count = millisecondList.size();
        float64      total = 0.0;
        for ( const float64 milliseconds : millisecondList )
        {
            total += milliseconds;
        }
        // 빈 표본은 위에서 돌아갔다 — 백분위는 늘 있다.
        const auto percentile = [&millisecondList]( uint32 percent )
        { return *SampleStats::findNearestRankPercentile( millisecondList, percent ); };
        summary._frameCount             = static_cast<uint32>( count );
        summary._averageMilliseconds    = total / static_cast<float64>( count );
        summary._minMilliseconds        = millisecondList.front();
        summary._maxMilliseconds        = millisecondList.back();
        summary._p50Milliseconds        = percentile( SampleStats::kPercentMedian );
        summary._p95Milliseconds        = percentile( SampleStats::kPercentHigh );
        summary._p99Milliseconds        = percentile( SampleStats::kPercentTail );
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
