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
    namespace
    {
        /**
         * @brief 누적 값 둘의 차를 초당 값으로 바꿉니다. 줄었거나(연결 통계가 새로 시작) 시간이 흐르지 않았으면 0 입니다.
         * @details 패킷 · 재전송 · 복제 셈이 모두 이 하나로 초당 값을 낸다(누적 값을 읽는 약속이 둘로 갈라지지 않게).
         */
        float32 computeRate( uint64 previous, uint64 current, float64 elapsedSeconds )
        {
            if ( current < previous || elapsedSeconds <= 0.0 )
                return 0.0f;
            return static_cast<float32>( static_cast<float64>( current - previous ) / elapsedSeconds );
        }
    } // namespace

    const EditorNetProfilerSample* EditorNetProfilerSeries::findLatest() const
    {
        return _ring.empty() ? nullptr : &_ring.back();
    }

    void EditorNetProfilerSeries::copyChannel( EditorNetProfilerChannel channel, vector<float32>& outListValue ) const
    {
        outListValue.clear();
        outListValue.reserve( _ring.size() );
        for ( const EditorNetProfilerSample& sample : _ring )
        {
            outListValue.push_back( sample._arrValue[channel] );
        }
    }

    float32 EditorNetProfilerSeries::computePeak( EditorNetProfilerChannel channel ) const
    {
        float32 peak = 0.0f;
        for ( const EditorNetProfilerSample& sample : _ring )
        {
            peak = MathUtil::max( peak, sample._arrValue[channel] );
        }
        return peak;
    }

    EditorNetProfilerSample EditorNetProfilerSample::makeSample( const NetStatsReport* pPrevious, Duration elapsed, const NetStatsReport& report )
    {
        EditorNetProfilerSample sample;
        sample._arrValue[EditorNetProfilerChannel::SentBytesPerSecond]     = report._sentBytesPerSecond;
        sample._arrValue[EditorNetProfilerChannel::ReceivedBytesPerSecond] = report._receivedBytesPerSecond;
        sample._arrValue[EditorNetProfilerChannel::RttMilliseconds]        = report._rttMilliseconds;
        sample._arrValue[EditorNetProfilerChannel::LossPercent]            = report._lossPercent;
        if ( pPrevious == nullptr )
            return sample;
        const float64 elapsedSeconds = elapsed.toSeconds();
        sample._arrValue[EditorNetProfilerChannel::SentPacketsPerSecond] =
            computeRate( pPrevious->_sentPacketCount, report._sentPacketCount, elapsedSeconds );
        sample._arrValue[EditorNetProfilerChannel::ReceivedPacketsPerSecond] =
            computeRate( pPrevious->_receivedPacketCount, report._receivedPacketCount, elapsedSeconds );
        sample._arrValue[EditorNetProfilerChannel::ResentMessagesPerSecond] =
            computeRate( pPrevious->_resentMessageCount, report._resentMessageCount, elapsedSeconds );
        return sample;
    }

    void EditorNetProfilerSample::computeTypeShares( const vector<NetStatsTypeEntry>& listEntry, vector<EditorNetTypeShare>& outListShare )
    {
        outListShare.clear();
        uint64 totalBytes = 0;
        for ( const NetStatsTypeEntry& entry : listEntry )
        {
            totalBytes += entry._byteCount;
            // 종류는 많아야 수십 개라 차례로 본다.
            EditorNetTypeShare* pShare = VectorUtil::findBy<&EditorNetTypeShare::_type>( outListShare, entry._type );
            if ( pShare == nullptr )
            {
                outListShare.push_back( EditorNetTypeShare{ entry._messageCount, entry._byteCount, 0.0f, entry._type } );
                continue;
            }
            pShare->_messageCount += entry._messageCount;
            pShare->_byteCount += entry._byteCount;
        }
        for ( EditorNetTypeShare& share : outListShare )
        {
            share._share = totalBytes > 0 ? static_cast<float32>( static_cast<float64>( share._byteCount ) / static_cast<float64>( totalBytes ) ) : 0.0f;
        }
        VectorUtil::sort( outListShare, Lexicographic<Descending<&EditorNetTypeShare::_byteCount>, Ascending<&EditorNetTypeShare::_type>>{} ); // 큰 것부터, 같으면 종류 번호 순
    }

    void EditorNetProfilerSample::computeReplicaRates( const vector<NetStatsReplicaEntry>& listPrevious, const vector<NetStatsReplicaEntry>& listCurrent, float64 elapsedSeconds,
                                                       vector<EditorNetReplicaRate>& outListRate )
    {
        outListRate.clear();
        if ( elapsedSeconds <= 0.0 )
            return;
        // 항목은 오브젝트별 이름이라 보고마다 수천이 될 수 있다 — 앞 보고를 이름으로 한 번 색인해 N^2 로 훑지 않는다(이름이 겹치면 첫 항목).
        unordered_map<string, const NetStatsReplicaEntry*> mapPrevious;
        mapPrevious.reserve( listPrevious.size() );
        for ( const NetStatsReplicaEntry& previous : listPrevious )
        {
            mapPrevious.emplace( previous._name, &previous );
        }
        float64 totalBytesPerSecond = 0.0;
        for ( const NetStatsReplicaEntry& current : listCurrent )
        {
            EditorNetReplicaRate rate;
            rate._name                               = current._name;
            const auto                  itPrevious   = mapPrevious.find( current._name );
            const NetStatsReplicaEntry* pPrevious    = itPrevious != mapPrevious.end() ? itPrevious->second : nullptr;
            const bool                  bHasBaseline = pPrevious != nullptr && pPrevious->_updateCount <= current._updateCount && pPrevious->_byteCount <= current._byteCount;
            rate._updatesPerSecond                   = bHasBaseline ? computeRate( pPrevious->_updateCount, current._updateCount, elapsedSeconds ) : 0.0f;
            rate._bytesPerSecond                     = bHasBaseline ? computeRate( pPrevious->_byteCount, current._byteCount, elapsedSeconds ) : 0.0f;
            totalBytesPerSecond += static_cast<float64>( rate._bytesPerSecond );
            outListRate.push_back( rate );
        }
        for ( EditorNetReplicaRate& rate : outListRate )
        {
            rate._share = totalBytesPerSecond > 0.0 ? static_cast<float32>( static_cast<float64>( rate._bytesPerSecond ) / totalBytesPerSecond ) : 0.0f;
        }
        VectorUtil::sort( outListRate, []( const EditorNetReplicaRate& left, const EditorNetReplicaRate& right )
        {
            return left._bytesPerSecond != right._bytesPerSecond ? left._bytesPerSecond > right._bytesPerSecond : left._name < right._name;
        } );
    }

    EditorNetProfilerHistory::EditorNetProfilerHistory()
        : _listTrack{}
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
        if ( _listTrack.size() < static_cast<size_t>( processCount ) )
            _listTrack.resize( static_cast<size_t>( processCount ) );
        for ( int32 processIndex = 0; processIndex < processCount; ++processIndex )
        {
            const EditorNetPlayProcessStatus& status = session.getProcessStatus( processIndex );
            EditorNetProfilerTrack&           track  = _listTrack[static_cast<size_t>( processIndex )];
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
        if ( _listTrack.size() <= static_cast<size_t>( processIndex ) )
            _listTrack.resize( static_cast<size_t>( processIndex ) + 1 );
        EditorNetProfilerTrack& track   = _listTrack[static_cast<size_t>( processIndex )];
        const Duration          elapsed = time - track._lastTime;
        EditorNetProfilerSample::computeReplicaRates( track._lastReport._listReplicaEntry, report._listReplicaEntry, elapsed.toSeconds(), track._listReplicaRate );
        if ( track._bHasReport == false )
            track._listReplicaRate.clear();
        track._series.push( EditorNetProfilerSample::makeSample( track._bHasReport ? &track._lastReport : nullptr, elapsed, report ) );
        track._lastReport = report;
        track._lastTime   = time;
        track._bHasReport = true;
    }

    void EditorNetProfilerHistory::clear()
    {
        _listTrack.clear();
        _lastQuery     = MonotonicNanoseconds{};
        _sessionSerial = 0;
        _bQueried      = SW_FALSE;
    }

    const EditorNetProfilerTrack* EditorNetProfilerHistory::findTrack( int32 processIndex ) const
    {
        if ( processIndex < 0 || _listTrack.size() <= static_cast<size_t>( processIndex ) )
            return nullptr;
        return &_listTrack[static_cast<size_t>( processIndex )];
    }

    int32 EditorNetProfilerHistory::computeSampleCount() const
    {
        int32 count = 0;
        for ( const EditorNetProfilerTrack& track : _listTrack )
        {
            count += track._series.getCount();
        }
        return count;
    }

    float32 EditorNetProfilerHistory::computePeak( EditorNetProfilerChannel channel ) const
    {
        float32 peak = 0.0f;
        for ( const EditorNetProfilerTrack& track : _listTrack )
        {
            peak = MathUtil::max( peak, track._series.computePeak( channel ) );
        }
        return peak;
    }

    void EditorNetProfilerHistory::collectTypeEntries( NetFlowDirection direction, vector<NetStatsTypeEntry>& outListEntry ) const
    {
        for ( const EditorNetProfilerTrack& track : _listTrack )
        {
            if ( track._bHasReport == false )
                continue;
            const vector<NetStatsTypeEntry>& listEntry = track._lastReport.getTypeEntries( direction );
            outListEntry.insert( outListEntry.end(), listEntry.begin(), listEntry.end() );
        }
    }
} // namespace sw::editor
