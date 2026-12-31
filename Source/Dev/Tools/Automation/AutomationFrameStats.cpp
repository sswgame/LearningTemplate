#include "pch.h"

#include "Dev/Tools/Automation/AutomationFrameStats.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Diagnostics/SampleStats.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Diagnostics/Profiling/FrameProfileReport.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        // 스코프 줄의 칸 이름(`FrameProfileScopeSummary`) — 프레임 하나의 값이라 시간 칸 다섯이 같은 값을 받는다.
        constexpr const utf8* kArrScopeTimeKey[] = { SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _avgMicro ), SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _p50Micro ),
                                                     SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _p99Micro ), SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _minMicro ),
                                                     SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _maxMicro ) };
    } // namespace

    AutomationFrameStats::AutomationFrameStats()
        : _listFrameMilliseconds{}
        , _listWorstFrameScope{}
        , _lastFrameEnd{}
        , _worstFrameIndex{ 0 }
        , _bRecording{ SW_FALSE }
    {
    }

    void AutomationFrameStats::begin()
    {
        _listFrameMilliseconds.clear();
        _listWorstFrameScope.clear();
        _lastFrameEnd    = MonotonicClock::now();
        _worstFrameIndex = 0;
        _bRecording      = SW_TRUE;
    }

    bool AutomationFrameStats::end( Summary& outSummary )
    {
        if ( _bRecording == false )
            return false;
        _bRecording                     = SW_FALSE;
        outSummary                      = summarize( std::move( _listFrameMilliseconds ) );
        outSummary._listWorstFrameScope = std::move( _listWorstFrameScope );
        _listFrameMilliseconds.clear();
        _listWorstFrameScope.clear();
        return true;
    }

    void AutomationFrameStats::onFrameEnd( const FrameProfilerSubsystem& profiler )
    {
        if ( _bRecording == false )
            return;
        const MonotonicNanoseconds now = MonotonicClock::now();
        recordFrame( ( now - _lastFrameEnd ).toSeconds() * static_cast<float64>( constant::time::kMillisecondsPerSecond ), profiler );
        _lastFrameEnd = now;
    }

    void AutomationFrameStats::recordFrame( float64 milliseconds, const FrameProfilerSubsystem& profiler )
    {
        const bool bWorst = _listFrameMilliseconds.empty() || milliseconds > _listFrameMilliseconds[_worstFrameIndex];
        _listFrameMilliseconds.push_back( milliseconds );
        if ( bWorst == false )
            return;
        _worstFrameIndex = _listFrameMilliseconds.size() - 1;
        profiler.collectLastFrameScopes( _listWorstFrameScope );
    }

    AutomationFrameStats::Summary AutomationFrameStats::summarize( vector<float64> listMillisecond )
    {
        Summary summary;
        // 측정 창의 `FrameProfileReport::_listWorstFrameMicro` 와 같은 꼴(늘 같은 수, 모자란 칸은 0)이라 읽는 쪽이 두 기록을 한 식으로 센다.
        summary._listWorstMilliseconds.assign( FrameProfileReport::kWorstFrameCount, 0.0 );
        if ( listMillisecond.empty() )
            return summary;
        VectorUtil::sort( listMillisecond );
        const size_t count = listMillisecond.size();
        for ( size_t rank = 0; rank < summary._listWorstMilliseconds.size() && rank < count; ++rank )
        {
            summary._listWorstMilliseconds[rank] = listMillisecond[count - 1 - rank];
        }
        float64 total = 0.0;
        for ( const float64 milliseconds : listMillisecond )
        {
            total += milliseconds;
        }
        // 빈 표본은 위에서 돌아갔다 — 백분위는 늘 있다.
        const auto percentile = [&listMillisecond]( uint32 percent )
        { return *SampleStats::findNearestRankPercentile( listMillisecond, percent ); };
        summary._frameCount             = static_cast<uint32>( count );
        summary._averageMilliseconds    = total / static_cast<float64>( count );
        summary._minMilliseconds        = listMillisecond.front();
        summary._maxMilliseconds        = listMillisecond.back();
        summary._p50Milliseconds        = percentile( SampleStats::kPercentMedian );
        summary._p95Milliseconds        = percentile( SampleStats::kPercentHigh );
        summary._p99Milliseconds        = percentile( SampleStats::kPercentTail );
        summary._averageFramesPerSecond = summary._averageMilliseconds > 0.0 ? static_cast<float64>( constant::time::kMillisecondsPerSecond ) / summary._averageMilliseconds : 0.0;
        return summary;
    }

    string AutomationFrameStats::toJSON( const Summary& summary, string_view scenarioName )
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
        writer.key( "worstMs" );
        writer.beginArray();
        for ( const float64 milliseconds : summary._listWorstMilliseconds )
        {
            writer.valueFloat( milliseconds );
        }
        writer.endArray();
        writer.key( "p50Ms" );
        writer.valueFloat( summary._p50Milliseconds );
        writer.key( "p95Ms" );
        writer.valueFloat( summary._p95Milliseconds );
        writer.key( "p99Ms" );
        writer.valueFloat( summary._p99Milliseconds );
        writer.key( "averageFps" );
        writer.valueFloat( summary._averageFramesPerSecond );
        // 리플렉션 쓰기(`JSONSerializer`)는 줄마다 트리 노드를 할당해 측정 창의 프레임당 할당 수를 흔든다 — 손으로 쓰고, 칸이 `FrameProfileScopeSummary` 와 같은지는
        // 테스트(`AutomationFrameStatsTest.JSONScopeRowsMatchReportRows`)가 리플렉션이 쓴 줄과 견준다.
        writer.key( "worstFrameScopes" );
        writer.beginArray();
        FrameProfileScopeSummary row; // 줄마다 되쓴다 — 이름 칸의 할당을 줄마다 새로 하지 않는다
        for ( const FrameStatsScopeSample& scope : summary._listWorstFrameScope )
        {
            FrameProfilerSubsystem::fillFrameScopeSummary( scope, row );
            writer.beginObject();
            writer.key( SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _name ) );
            writer.valueString( row._name );
            writer.key( SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _sampledFrames ) );
            writer.valueInt( row._sampledFrames );
            for ( const utf8* const pKey : kArrScopeTimeKey )
            {
                writer.key( pKey );
                writer.valueInt( row._maxMicro ); // 프레임 하나라 시간 칸 다섯이 같은 값이다
            }
            writer.key( SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _callsPerFrameX10 ) );
            writer.valueInt( row._callsPerFrameX10 );
            writer.key( SW_PROPERTY_NAME_TEXT( FrameProfileScopeSummary, _idleWorkersX10 ) );
            writer.valueInt( row._idleWorkersX10 );
            writer.endObject();
        }
        writer.endArray();
        writer.endObject();
        return json;
    }
} // namespace sw
