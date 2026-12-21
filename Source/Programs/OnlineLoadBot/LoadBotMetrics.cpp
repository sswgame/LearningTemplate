#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBotMetrics.h"

#include "Core/Algorithm/SampleStatistics.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Serialization/Serializer/JSONSerializer.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct LoadBotMetricsInternal
        {
            static constexpr size_t kActionCount          = kEnumCount<LoadBotAction>;
            static constexpr uint8  kJSONIndent           = 2;
            static constexpr int64  kMicrosecondsPerTenth = 100;
            static constexpr int32  kActionColumnWidth    = 22;
            static constexpr int32  kNumberColumnWidth    = 10;
            static constexpr int64  kBasisPointScale      = 10000; ///< 비율을 만분율 정수로 — 표는 "퍼센트.두 자리"
            static constexpr int64  kPercentScale         = 100;
            static constexpr int64  kDecimalBase          = 10; ///< 퍼센트의 소수 두 자리를 한 자리씩 쓴다

            /** @brief @p part / @p whole 의 만분율입니다(전체가 0 이면 0). */
            static int64 computeBasisPoints( int64 part, int64 whole ) { return whole > 0 ? part * kBasisPointScale / whole : 0; }

            /** @brief 만분율을 "퍼센트.두 자리" 글로 씁니다. */
            static string makePercentText( int64 basisPoints )
            {
                utf8 arrBuffer[constant::buffer::kMax32];
                formatTruncated( arrBuffer, constant::buffer::kMax32, "%#.%#%#", basisPoints / kPercentScale, ( basisPoints % kPercentScale ) / kDecimalBase, basisPoints % kDecimalBase );
                return string( arrBuffer );
            }

            static string makeBusyErrorKey()
            {
                StringBuilder<constant::buffer::kMax32> key;
                key.appendFormat( "code%#", OnlineError::kBusy );
                return key.toString();
            }

            /** @brief 칸 하나를 너비에 맞춰 붙입니다(글은 왼쪽, 수는 오른쪽 정렬). */
            static void appendCell( string& outText, string_view cell, int32 width, bool bLeft )
            {
                const int32 padCount = MathUtil::max( 0, width - static_cast<int32>( cell.size() ) );
                if ( bLeft )
                    outText += cell;
                outText.append( static_cast<size_t>( padCount ), ' ' );
                if ( bLeft == false )
                    outText += cell;
                outText += ' ';
            }

            /** @brief 마이크로초를 "밀리초.한 자리" 글로 씁니다. */
            static string makeMillisecondText( int64 microseconds )
            {
                utf8 arrBuffer[constant::buffer::kMax32];
                formatTruncated( arrBuffer, constant::buffer::kMax32, "%#.%#", microseconds / constant::time::kMicrosecondsPerMillisecond,
                                 ( microseconds % constant::time::kMicrosecondsPerMillisecond ) / kMicrosecondsPerTenth );
                return string( arrBuffer );
            }
        };
    } // namespace
} // namespace sw

// 보고서 JSON 의 모양이다. 칸 이름이 곧 키라 키를 손으로 다시 적지 않는다(`JSONSerializer::serialize`).
namespace sw
{
    /** @brief 연결 사건 수입니다. */
    REFLECT()
    struct LoadBotConnectionReport
    {
        REFLECT_BODY();
        PROPERTY()
        int64 _opened{ 0 };
        PROPERTY()
        int64 _failed{ 0 };
        PROPERTY()
        int64 _closed{ 0 };
    };

    /** @brief 보고서 JSON 하나입니다. */
    REFLECT()
    struct LoadBotReport
    {
        REFLECT_BODY();
        PROPERTY()
        string _scenario{};
        PROPERTY()
        int32 _botCount{ 0 };
        PROPERTY()
        string _pacing{}; ///< `open` · `closed` — 지연이 보내려던 시각 기준인지(열린 루프) 보고서만 보고 안다
        PROPERTY()
        int64 _elapsedMs{ 0 };
        PROPERTY()
        vector<LoadBotActionSummary> _listAction{};
        PROPERTY()
        map<string, int64> _mapError{};
        PROPERTY()
        map<string, int64> _mapPush{}; ///< 알림 종류 번호(글) → 받은 수
        PROPERTY()
        LoadBotConnectionReport _connection{};
        PROPERTY()
        int64 _matchCount{ 0 };
        PROPERTY()
        string _executor{}; ///< `constant_arrival_rate` · `per_vu_iterations`
        PROPERTY()
        int64 _droppedArrivalCount{ 0 };
        PROPERTY()
        int64 _busyCount{ 0 };
        PROPERTY()
        int64 _busyBasisPoints{ 0 }; ///< 만분율 — kBusy / 끝낸 동작
        PROPERTY()
        int64 _conflictRetryBasisPoints{ 0 }; ///< 만분율 — 저장소 충돌 / 커밋
        PROPERTY()
        LoadBotServerStats _server{};
    };
} // namespace sw

namespace sw
{
    LoadBotMetrics::LoadBotMetrics()
        : _listSampleByAction{}
        , _listErrorCountByAction{}
        , _listMatchID{}
        , _mapErrorKeyToCount{}
        , _mapPushKindToCount{}
        , _openedCount{ 0 }
        , _failedCount{ 0 }
        , _disconnectCount{ 0 }
        , _droppedArrivalCount{ 0 }
        , _serverStats{}
    {
        _listSampleByAction.resize( LoadBotMetricsInternal::kActionCount ); // 중괄호는 원소 목록으로 읽힌다 — 크기는 여기서
        _listErrorCountByAction.resize( LoadBotMetricsInternal::kActionCount, 0 );
    }

    void LoadBotMetrics::recordLatency( LoadBotAction action, Duration latency, string_view errorKey )
    {
        const size_t actionIndex = static_cast<size_t>( action );
        _listSampleByAction[actionIndex].push_back( MathUtil::max<int64>( latency.toMicroseconds(), 0 ) ); // 표본은 마이크로초 정수로 들어 정렬 · 백분위를 정수로 한다
        if ( errorKey.empty() )
            return;
        ++_listErrorCountByAction[actionIndex];
        // 이종 조회(map 기본 비교자 std::less<void>, SortedContainerBase.h 의 find 는 템플릿 키): 있는 키는 임시 string 없이 센다.
        const auto errorIt = _mapErrorKeyToCount.find( errorKey );
        if ( errorIt != _mapErrorKeyToCount.end() )
            ++errorIt->second;
        else
            _mapErrorKeyToCount.try_emplace( string( errorKey ), 1 );
    }

    void LoadBotMetrics::recordPush( uint16 pushKind )
    {
        ++_mapPushKindToCount[pushKind];
    }

    void LoadBotMetrics::recordConnection( bool bOpened )
    {
        if ( bOpened )
            ++_openedCount;
        else
            ++_failedCount;
    }

    void LoadBotMetrics::recordDisconnect()
    {
        ++_disconnectCount;
    }

    void LoadBotMetrics::recordMatch( uint64 matchID )
    {
        _listMatchID.push_back( matchID );
    }

    void LoadBotMetrics::summarize( vector<LoadBotActionSummary>& outListSummary ) const
    {
        for ( size_t actionIndex = 0; actionIndex < LoadBotMetricsInternal::kActionCount; ++actionIndex )
        {
            vector<int64> listSorted = _listSampleByAction[actionIndex];
            if ( listSorted.empty() )
                continue;
            VectorUtil::sort( listSorted );
            LoadBotActionSummary& summary = outListSummary.emplace_back();
            summary._actionName           = toString( static_cast<LoadBotAction>( actionIndex ) );
            // 빈 표본은 위에서 건너뛰었다 — 백분위는 늘 있다.
            summary._p50Us      = *SampleStatistics::findNearestRankPercentile( listSorted, SampleStatistics::kPercentMedian );
            summary._p95Us      = *SampleStatistics::findNearestRankPercentile( listSorted, SampleStatistics::kPercentHigh );
            summary._p99Us      = *SampleStatistics::findNearestRankPercentile( listSorted, SampleStatistics::kPercentTail );
            summary._maxUs      = listSorted.back();
            summary._count      = static_cast<int64>( listSorted.size() );
            summary._errorCount = _listErrorCountByAction[actionIndex];
        }
    }

    string LoadBotMetrics::formatTable( Duration elapsed ) const
    {
        using Internal = LoadBotMetricsInternal;
        vector<LoadBotActionSummary> listSummary;
        summarize( listSummary );
        string text;
        Internal::appendCell( text, "action", Internal::kActionColumnWidth, true );
        for ( const string_view header : { "count", "errors", "p50 ms", "p95 ms", "p99 ms", "max ms" } )
        {
            Internal::appendCell( text, header, Internal::kNumberColumnWidth, false );
        }
        text += '\n';
        for ( const LoadBotActionSummary& summary : listSummary )
        {
            Internal::appendCell( text, summary._actionName, Internal::kActionColumnWidth, true );
            Internal::appendCell( text, to_string( summary._count ), Internal::kNumberColumnWidth, false );
            Internal::appendCell( text, to_string( summary._errorCount ), Internal::kNumberColumnWidth, false );
            Internal::appendCell( text, Internal::makeMillisecondText( summary._p50Us ), Internal::kNumberColumnWidth, false );
            Internal::appendCell( text, Internal::makeMillisecondText( summary._p95Us ), Internal::kNumberColumnWidth, false );
            Internal::appendCell( text, Internal::makeMillisecondText( summary._p99Us ), Internal::kNumberColumnWidth, false );
            Internal::appendCell( text, Internal::makeMillisecondText( summary._maxUs ), Internal::kNumberColumnWidth, false );
            text += '\n';
        }
        const int64 completedCount = getTotalCompletedCount();
        const int64 elapsedMs      = elapsed.toMilliseconds(); // 표의 글 칸
        const int64 perSecond      = elapsedMs > 0 ? completedCount * constant::time::kMillisecondsPerSecond / elapsedMs : 0;
        utf8        arrLine[constant::buffer::kMax512];
        formatTruncated( arrLine, constant::buffer::kMax512, "elapsed %# ms, %# actions (%#/s), errors %#, connections opened %# failed %# closed %#, matches %#\n",
                         elapsedMs, completedCount, perSecond, getTotalErrorCount(), _openedCount, _failedCount, _disconnectCount, getDistinctMatchCount() );
        text += arrLine;
        const int64 busyCount = getBusyCount();
        formatTruncated( arrLine, constant::buffer::kMax512, "kBusy %# (%# percent of actions), dropped arrivals %#\n", busyCount,
                         Internal::makePercentText( Internal::computeBasisPoints( busyCount, completedCount ) ).c_str(), _droppedArrivalCount );
        text += arrLine;
        const LoadBotServerStats& server = _serverStats;
        if ( server._bRead == SW_TRUE )
        {
            formatTruncated( arrLine, constant::buffer::kMax512, "store commits %# conflicts %# (conflict retry %# percent), ledger %# (assets %# unbalanced %# journals %# negative escrows %# unreadable %#)\n",
                             server._commitCount, server._conflictCount, Internal::makePercentText( Internal::computeBasisPoints( server._conflictCount, server._commitCount ) ).c_str(),
                             server._bBalanced == SW_TRUE ? "balanced" : "NOT BALANCED", server._assetCount, server._mismatchedAssetCount, server._journalCount,
                             server._negativeEscrowCount, server._unreadableRecordCount );
            text += arrLine;
        }
        else
        {
            text += "store and ledger stats: not read (remote server - only --local-server reads them)\n";
        }
        for ( const auto& [errorKey, count] : _mapErrorKeyToCount )
        {
            formatTruncated( arrLine, constant::buffer::kMax512, "error %# x%#\n", errorKey.c_str(), count );
            text += arrLine;
        }
        for ( const auto& [pushKind, count] : _mapPushKindToCount )
        {
            formatTruncated( arrLine, constant::buffer::kMax512, "push %# x%#\n", static_cast<uint32>( pushKind ), count );
            text += arrLine;
        }
        return text;
    }

    expected<string> LoadBotMetrics::formatJSON( const LoadBotScenario& scenario, Duration elapsed ) const
    {
        using Internal = LoadBotMetricsInternal;
        LoadBotReport report;
        report._scenario  = scenario._name;
        report._botCount  = scenario._botCount;
        report._pacing    = toString( scenario._pacing );
        report._elapsedMs = elapsed.toMilliseconds();
        summarize( report._listAction );
        report._mapError = _mapErrorKeyToCount;
        for ( const auto& [pushKind, count] : _mapPushKindToCount )
        {
            report._mapPush[to_string( pushKind )] = count;
        }
        report._connection._opened       = _openedCount;
        report._connection._failed       = _failedCount;
        report._connection._closed       = _disconnectCount;
        report._matchCount               = getDistinctMatchCount();
        report._executor                 = toString( scenario._executor );
        report._droppedArrivalCount      = _droppedArrivalCount;
        report._busyCount                = getBusyCount();
        report._busyBasisPoints          = Internal::computeBasisPoints( report._busyCount, getTotalCompletedCount() );
        report._conflictRetryBasisPoints = Internal::computeBasisPoints( _serverStats._conflictCount, _serverStats._commitCount );
        report._server                   = _serverStats;
        return JSONSerializer::serialize( &report, *LoadBotReport::StaticType(), SerializeWriteParams().withIndent( Internal::kJSONIndent ) );
    }

    int64 LoadBotMetrics::getCompletedCount( LoadBotAction action ) const
    {
        return static_cast<int64>( _listSampleByAction[static_cast<size_t>( action )].size() );
    }

    int64 LoadBotMetrics::getErrorCount( LoadBotAction action ) const
    {
        return _listErrorCountByAction[static_cast<size_t>( action )];
    }

    int64 LoadBotMetrics::getTotalCompletedCount() const
    {
        int64 count = 0;
        for ( const vector<int64>& listSample : _listSampleByAction )
        {
            count += static_cast<int64>( listSample.size() );
        }
        return count;
    }

    int64 LoadBotMetrics::getTotalErrorCount() const
    {
        int64 count = 0;
        for ( const int64 errorCount : _listErrorCountByAction )
        {
            count += errorCount;
        }
        return count;
    }

    int64 LoadBotMetrics::getErrorKeyCount( string_view errorKey ) const
    {
        const auto errorIt = _mapErrorKeyToCount.find( errorKey );
        return errorIt != _mapErrorKeyToCount.end() ? errorIt->second : 0;
    }

    int64 LoadBotMetrics::getBusyCount() const
    {
        return getErrorKeyCount( LoadBotMetricsInternal::makeBusyErrorKey() );
    }

    int64 LoadBotMetrics::getPushCount( uint16 pushKind ) const
    {
        const auto pushIt = _mapPushKindToCount.find( pushKind );
        return pushIt != _mapPushKindToCount.end() ? pushIt->second : 0;
    }

    int64 LoadBotMetrics::getDistinctMatchCount() const
    {
        vector<uint64> listMatchID = _listMatchID;
        VectorUtil::sort( listMatchID );
        return static_cast<int64>( std::unique( listMatchID.begin(), listMatchID.end() ) - listMatchID.begin() );
    }
} // namespace sw

#include "LoadBotMetrics.cpp.gen.inl"
