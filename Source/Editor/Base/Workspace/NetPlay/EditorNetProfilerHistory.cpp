#include "pch.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetProfilerHistory.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

#include <algorithm>

namespace sw::editor
{
    const EditorNetProfilerSample* EditorNetProfilerSeries::findLatest() const
    {
        return _ring.empty() ? nullptr : &_ring.back();
    }

    void EditorNetProfilerSeries::copyChannel( EditorNetProfilerChannel channel, vector<float32>& outValues ) const
    {
        outValues.clear();
        outValues.reserve( _ring.size() );
        for ( const EditorNetProfilerSample& sample : _ring )
        {
            outValues.push_back( sample._valueArray[channel] );
        }
    }

    float32 EditorNetProfilerSeries::computePeak( EditorNetProfilerChannel channel ) const
    {
        float32 peak = 0.0f;
        for ( const EditorNetProfilerSample& sample : _ring )
        {
            peak = MathUtil::max( peak, sample._valueArray[channel] );
        }
        return peak;
    }

    float32 EditorNetProfilerSample::computeRate( uint64 previous, uint64 current, float64 elapsedSeconds )
    {
        if ( current < previous || elapsedSeconds <= 0.0 )
            return 0.0f;
        return static_cast<float32>( static_cast<float64>( current - previous ) / elapsedSeconds );
    }

    EditorNetProfilerSample EditorNetProfilerSample::makeSample( const NetStatsReport* pPrevious, Duration elapsed, const NetStatsReport& report )
    {
        EditorNetProfilerSample sample;
        sample._valueArray[EditorNetProfilerChannel::SentBytesPerSecond]     = report._sentBytesPerSecond;
        sample._valueArray[EditorNetProfilerChannel::ReceivedBytesPerSecond] = report._receivedBytesPerSecond;
        sample._valueArray[EditorNetProfilerChannel::RttMilliseconds]        = report._rttMilliseconds;
        sample._valueArray[EditorNetProfilerChannel::LossPercent]            = report._lossPercent;
        if ( pPrevious == nullptr )
            return sample;
        const float64 elapsedSeconds = elapsed.toSeconds();
        sample._valueArray[EditorNetProfilerChannel::SentPacketsPerSecond] =
            computeRate( pPrevious->_sentPacketCount, report._sentPacketCount, elapsedSeconds );
        sample._valueArray[EditorNetProfilerChannel::ReceivedPacketsPerSecond] =
            computeRate( pPrevious->_receivedPacketCount, report._receivedPacketCount, elapsedSeconds );
        sample._valueArray[EditorNetProfilerChannel::ResentMessagesPerSecond] =
            computeRate( pPrevious->_resentMessageCount, report._resentMessageCount, elapsedSeconds );
        return sample;
    }

    void EditorNetProfilerSample::computeKindShares( const vector<NetStatsKindEntry>& entries, vector<EditorNetKindShare>& outShares )
    {
        outShares.clear();
        uint64 totalBytes = 0;
        for ( const NetStatsKindEntry& entry : entries )
        {
            totalBytes += entry._byteCount;
            // 종류는 많아야 수십 개라 차례로 본다.
            EditorNetKindShare* pShare = VectorUtil::findBy<&EditorNetKindShare::_kind>( outShares, entry._kind );
            if ( pShare == nullptr )
            {
                outShares.push_back( EditorNetKindShare{ entry._messageCount, entry._byteCount, 0.0f, entry._kind } );
                continue;
            }
            pShare->_messageCount += entry._messageCount;
            pShare->_byteCount += entry._byteCount;
        }
        for ( EditorNetKindShare& share : outShares )
        {
            share._share = totalBytes > 0 ? static_cast<float32>( static_cast<float64>( share._byteCount ) / static_cast<float64>( totalBytes ) ) : 0.0f;
        }
        VectorUtil::sort( outShares, Lexicographic<Descending<&EditorNetKindShare::_byteCount>, Ascending<&EditorNetKindShare::_kind>>{} ); // 큰 것부터, 같으면 종류 번호 순
    }

    void EditorNetProfilerSample::computeReplicaRates( const vector<NetStatsReplicaEntry>& previousList, const vector<NetStatsReplicaEntry>& currentList, float64 elapsedSeconds,
                                                       vector<EditorNetReplicaRate>& outRates )
    {
        outRates.clear();
        if ( elapsedSeconds <= 0.0 )
            return;
        // 항목은 오브젝트별 이름이라 보고마다 수천이 될 수 있다 — 앞 보고를 이름으로 한 번 색인해 N^2 로 훑지 않는다(이름이 겹치면 첫 항목).
        unordered_map<string, const NetStatsReplicaEntry*> previousMap;
        previousMap.reserve( previousList.size() );
        for ( const NetStatsReplicaEntry& previous : previousList )
        {
            previousMap.emplace( previous._name, &previous );
        }
        float64 totalBytesPerSecond = 0.0;
        for ( const NetStatsReplicaEntry& current : currentList )
        {
            EditorNetReplicaRate rate;
            rate._name                               = current._name;
            const auto                  itPrevious   = previousMap.find( current._name );
            const NetStatsReplicaEntry* pPrevious    = itPrevious != previousMap.end() ? itPrevious->second : nullptr;
            const bool                  bHasBaseline = pPrevious != nullptr && pPrevious->_updateCount <= current._updateCount && pPrevious->_byteCount <= current._byteCount;
            rate._updatesPerSecond                   = bHasBaseline ? computeRate( pPrevious->_updateCount, current._updateCount, elapsedSeconds ) : 0.0f;
            rate._bytesPerSecond                     = bHasBaseline ? computeRate( pPrevious->_byteCount, current._byteCount, elapsedSeconds ) : 0.0f;
            totalBytesPerSecond += static_cast<float64>( rate._bytesPerSecond );
            outRates.push_back( rate );
        }
        for ( EditorNetReplicaRate& rate : outRates )
        {
            rate._share = totalBytesPerSecond > 0.0 ? static_cast<float32>( static_cast<float64>( rate._bytesPerSecond ) / totalBytesPerSecond ) : 0.0f;
        }
        VectorUtil::sort( outRates, []( const EditorNetReplicaRate& left, const EditorNetReplicaRate& right )
        {
            return left._bytesPerSecond != right._bytesPerSecond ? left._bytesPerSecond > right._bytesPerSecond : left._name < right._name;
        } );
    }

    EditorNetProfilerHistory::EditorNetProfilerHistory()
        : _tracks{}
        , _lastQuery{}
        , _sessionSerial{ 0 }
        , _bQueried{ SW_FALSE }
    {
    }

    void EditorNetProfilerHistory::followSession( uint32 sessionSerial )
    {
        if ( _sessionSerial == sessionSerial )
            return;
        clear();
        _sessionSerial = sessionSerial;
    }

    void EditorNetProfilerHistory::update( EditorNetPlaySessionSubsystem& session, MonotonicNanoseconds now )
    {
        if ( session.isRunning() == false )
            return;
        followSession( session.getSessionSerial() );
        const int32 processCount = session.getProcessCount();
        if ( _tracks.size() < static_cast<size_t>( processCount ) )
            _tracks.resize( static_cast<size_t>( processCount ) );
        for ( int32 processIndex = 0; processIndex < processCount; ++processIndex )
        {
            const EditorNetPlayProcessStatus& status = session.getProcessStatus( processIndex );
            EditorNetProfilerTrack&           track  = _tracks[static_cast<size_t>( processIndex )];
            if ( status._statsReportCount != track._seenReportCount )
            {
                track._seenReportCount = status._statsReportCount;
                ingest( processIndex, status._statsReport, now );
            }
        }
        const bool bQueryDue = _bQueried == false || EditorNetProfilerSample::kQueryInterval <= now - _lastQuery;
        if ( bQueryDue == false )
            return;
        _bQueried  = SW_TRUE;
        _lastQuery = now;
        for ( int32 processIndex = 0; processIndex < processCount; ++processIndex )
        {
            (void)session.sendProcessCommand( processIndex, EditorNetProfilerSample::kStatsCommand ); // 끝난 프로세스는 false — 그 칸은 더 늘지 않는다
        }
    }

    void EditorNetProfilerHistory::ingest( int32 processIndex, const NetStatsReport& report, MonotonicNanoseconds time )
    {
        if ( processIndex < 0 )
            return;
        if ( _tracks.size() <= static_cast<size_t>( processIndex ) )
            _tracks.resize( static_cast<size_t>( processIndex ) + 1 );
        EditorNetProfilerTrack& track   = _tracks[static_cast<size_t>( processIndex )];
        const Duration          elapsed = time - track._lastTime;
        EditorNetProfilerSample::computeReplicaRates( track._lastReport._replicaEntries, report._replicaEntries, elapsed.toSeconds(), track._replicaRates );
        if ( track._bHasReport == false )
            track._replicaRates.clear();
        track._series.push( EditorNetProfilerSample::makeSample( track._bHasReport ? &track._lastReport : nullptr, elapsed, report ) );
        track._lastReport = report;
        track._lastTime   = time;
        track._bHasReport = true;
    }

    void EditorNetProfilerHistory::clear()
    {
        _tracks.clear();
        _lastQuery     = MonotonicNanoseconds{};
        _sessionSerial = 0;
        _bQueried      = SW_FALSE;
    }

    const EditorNetProfilerTrack* EditorNetProfilerHistory::findTrack( int32 processIndex ) const
    {
        if ( processIndex < 0 || _tracks.size() <= static_cast<size_t>( processIndex ) )
            return nullptr;
        return &_tracks[static_cast<size_t>( processIndex )];
    }

    int32 EditorNetProfilerHistory::computeSampleCount() const
    {
        int32 count = 0;
        for ( const EditorNetProfilerTrack& track : _tracks )
        {
            count += track._series.getCount();
        }
        return count;
    }

    float32 EditorNetProfilerHistory::computePeak( EditorNetProfilerChannel channel ) const
    {
        float32 peak = 0.0f;
        for ( const EditorNetProfilerTrack& track : _tracks )
        {
            peak = MathUtil::max( peak, track._series.computePeak( channel ) );
        }
        return peak;
    }

    void EditorNetProfilerHistory::collectKindEntries( NetStatsKindDirection direction, vector<NetStatsKindEntry>& outEntries ) const
    {
        for ( const EditorNetProfilerTrack& track : _tracks )
        {
            if ( track._bHasReport == false )
                continue;
            const vector<NetStatsKindEntry>& entries = track._lastReport.getKindEntries( direction );
            outEntries.insert( outEntries.end(), entries.begin(), entries.end() );
        }
    }
} // namespace sw::editor
