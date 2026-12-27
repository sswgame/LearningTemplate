#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerScopeHistory.h"

#include "Core/Algorithm/SampleStats.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Shell/Widgets/Model/EditorListFilter.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct ProfilerScopeHistoryInternal
        {
            static constexpr int32 kMedianPercentile = 50;
            static constexpr int32 kTailPercentile   = 99;

            /** @brief 안 불린 프레임 표시입니다. */
            static constexpr float32 kNoSample = -1.0f;
            /** @brief 캡처 파일의 첫 줄입니다(형식 버전). */
            static constexpr const utf8* kCaptureHeader = "SWProfilerCapture 0";
            /** @brief 읽는 캡처의 창 크기 상한(프레임)입니다 — 틀린 파일이 거대한 고리를 만들지 않게. */
            static constexpr uint64 kMaxLoadedWindow = 100000;
            /** @brief 정렬된 표본에서 @p percent 백분위를 고릅니다(`SampleStats` 의 최근접 순위). 표본이 없으면 `kNoSample` 입니다. */
            static float64 pickPercentile( const vector<float32>& listSorted, uint32 percent )
            {
                return static_cast<float64>( SampleStats::findNearestRankPercentile( listSorted, percent ).value_or( kNoSample ) );
            }

            /** @brief 열의 값입니다. 이름 열은 따로 비교합니다. */
            static float64 getColumnValue( const ProfilerScopeRow& row, ProfilerSortColumn column )
            {
                switch ( column )
                {
                    case ProfilerSortColumn::Name:
                        return 0.0;
                    case ProfilerSortColumn::Last:
                        return row._last;
                    case ProfilerSortColumn::Average:
                        return row._average;
                    case ProfilerSortColumn::P50:
                        return row._p50;
                    case ProfilerSortColumn::P99:
                        return row._p99;
                    case ProfilerSortColumn::Max:
                        return row._max;
                }
                return 0.0;
            }
        };
    } // namespace

    ProfilerScopeHistory::ProfilerScopeHistory( uint32 windowFrame )
        : _listTrack{}
        , _capturedFrameCount{ 0 }
        , _lastProfilerFrame{ UINT64_MAX }
        , _windowFrame{ windowFrame > 0 ? windowFrame : 1u }
        , _writeIndex{ 0 }
        , _bLoadedCapture{ SW_FALSE }
    {
    }

    bool ProfilerScopeHistory::capture( const FrameProfilerSubsystem& profiler )
    {
        // 프로파일러가 프레임을 접을 때마다 번호가 바뀐다(측정 세션의 워밍업 뒤 reset 은 0 으로 되돌린다 — 그것도 "바뀜" 이다).
        const uint64 profilerFrame = profiler.getFrameCount();
        if ( profilerFrame == _lastProfilerFrame || profiler.isEnabled() == false )
            return false;
        // 트랙 번호는 프로파일러 슬롯인데 연 캡처의 번호는 파일 순서다. 이어 담으면 새 값이 다른 이름의 트랙에 섞인다.
        if ( _bLoadedCapture == SW_TRUE )
            reset();
        _lastProfilerFrame = profilerFrame;

        const uint32 scopeCount = profiler.getScopeCount();
        for ( uint32 slot = 0; slot < scopeCount; ++slot )
        {
            const utf8* pName = profiler.findScopeName( slot );
            if ( pName == nullptr )
                continue;
            if ( slot >= _listTrack.size() )
                _listTrack.resize( slot + 1 );
            ScopeTrack& track = _listTrack[slot];
            if ( track._listValue.empty() )
            {
                track._name = pName;
                track._listValue.assign( _windowFrame, ProfilerScopeHistoryInternal::kNoSample );
            }
            // 카운터 표시는 처음 쌓일 때 선다 — 종류는 매번 다시 본다.
            const bool bCounter = profiler.isCounterScope( slot );
            track._kind         = classifyScope( profiler.getScopeDevice( slot ), bCounter );

            const uint64 count = profiler.getLastFrameCount( slot );
            float32      value = ProfilerScopeHistoryInternal::kNoSample;
            if ( count > 0 )
                value = bCounter ? static_cast<float32>( count ) : static_cast<float32>( static_cast<float64>( profiler.getLastFrameNanos( slot ) ) / constant::time::kNanosecondsPerMicrosecond );
            track._listValue[_writeIndex] = value;
        }
        // 이번 프레임에 레지스트리에 없던 트랙(아직 이름이 안 실린 항목)도 항목 하나를 비워 둔다 — 고리의 항목 번호가 모든 트랙에서 같아야 한다.
        for ( size_t slot = scopeCount; slot < _listTrack.size(); ++slot )
        {
            if ( _listTrack[slot]._listValue.empty() == false )
                _listTrack[slot]._listValue[_writeIndex] = ProfilerScopeHistoryInternal::kNoSample;
        }

        _writeIndex = ( _writeIndex + 1 ) % _windowFrame;
        ++_capturedFrameCount;
        return true;
    }

    void ProfilerScopeHistory::reset()
    {
        _listTrack.clear();
        _capturedFrameCount = 0;
        _lastProfilerFrame  = UINT64_MAX;
        _writeIndex         = 0;
        _bLoadedCapture     = SW_FALSE;
    }

    void ProfilerScopeHistory::makeRows( const ProfilerRowQuery& query, vector<ProfilerScopeRow>& outListRow ) const
    {
        const EditorListFilter filter{ string_view( query._filterText ) };
        // 줄(이름 글 포함)과 정렬용 표본 저장 공간을 다시 쓴다 — 프로파일러 프레임마다 트랙 수만큼 할당하지 않는다.
        vector<float32> listSorted;
        listSorted.reserve( _windowFrame );
        size_t rowCount = 0;
        for ( const ScopeTrack& track : _listTrack )
        {
            const bool bSkipTrack = track._listValue.empty() || track._kind != query._kind || filter.matches( track._name ) == false;
            if ( bSkipTrack )
                continue;
            if ( rowCount == outListRow.size() )
                outListRow.push_back( ProfilerScopeRow{} );
            ProfilerScopeRow& row = outListRow[rowCount];
            fillRow( track, query._frameOffset, listSorted, row );
            if ( row._sampleCount == 0 )
                continue; // 이 자리는 다음 트랙이 덮는다
            ++rowCount;
        }
        outListRow.resize( rowCount );

        const ProfilerSortColumn column = query._sortColumn;
        const SortOrder          order  = query._sortOrder;
        VectorUtil::sort<SortStability::Stable>( outListRow, [column, order]( const ProfilerScopeRow& left, const ProfilerScopeRow& right )
        {
            const ProfilerScopeRow& lhs = order == SortOrder::Descending ? right : left;
            const ProfilerScopeRow& rhs = order == SortOrder::Descending ? left : right;
            if ( column == ProfilerSortColumn::Name )
                return lhs._name < rhs._name;
            return ProfilerScopeHistoryInternal::getColumnValue( lhs, column ) < ProfilerScopeHistoryInternal::getColumnValue( rhs, column );
        } );
    }

    bool ProfilerScopeHistory::copySeries( const string& scopeName, vector<float32>& outListValue ) const
    {
        outListValue.clear();
        for ( const ScopeTrack& track : _listTrack )
        {
            if ( track._listValue.empty() || track._name != scopeName )
                continue;
            // 오래된 것부터 — 다음에 쓸 항목이 가장 오래된 항목이다.
            outListValue.reserve( _windowFrame );
            for ( uint32 offset = 0; offset < _windowFrame; ++offset )
            {
                const float32 value = track._listValue[( _writeIndex + offset ) % _windowFrame];
                outListValue.push_back( value < 0.0f ? 0.0f : value );
            }
            return true;
        }
        return false;
    }

    bool ProfilerScopeHistory::readValue( const string& scopeName, uint32 frameOffset, float32& outValue ) const
    {
        if ( frameOffset >= _windowFrame )
            return false;
        for ( const ScopeTrack& track : _listTrack )
        {
            if ( track._listValue.empty() || track._name != scopeName )
                continue;
            const float32 value = track._listValue[( _writeIndex + _windowFrame * 2 - 1 - frameOffset ) % _windowFrame];
            if ( value < 0.0f )
                return false;
            outValue = value;
            return true;
        }
        return false;
    }

    bool ProfilerScopeHistory::saveToFile( const AbsolutePath& filePath ) const
    {
        string text = ProfilerScopeHistoryInternal::kCaptureHeader;
        text += "\nwindow ";
        text += to_string( static_cast<uint64>( _windowFrame ) );
        text += "\ncaptured ";
        text += to_string( _capturedFrameCount );
        text += "\n";
        for ( const ScopeTrack& track : _listTrack )
        {
            if ( track._listValue.empty() )
                continue;
            text += to_string( static_cast<uint64>( track._kind ) );
            text += "\t";
            text += track._name;
            text += "\t";
            // 오래된 것부터 — 다음에 쓸 항목이 가장 오래된 항목이다.
            for ( uint32 offset = 0; offset < _windowFrame; ++offset )
            {
                StringBuilder<>::appendFormatTo( text, "%#%.3f", offset == 0 ? "" : ",", static_cast<float64>( track._listValue[( _writeIndex + offset ) % _windowFrame] ) );
            }
            text += "\n";
        }
        return FileUtil::writeFile( filePath, text ).has_value();
    }

    bool ProfilerScopeHistory::loadFromFile( const AbsolutePath& filePath )
    {
        string text;
        if ( FileUtil::readTextFile( filePath, text ).has_value() == false )
            return false;
        const vector<string_view> listLine = StringUtil::split( text, "\n", StringUtil::kSplitDropEmpty );
        if ( listLine.size() < 3 || StringUtil::trim( listLine[0] ) != ProfilerScopeHistoryInternal::kCaptureHeader )
            return false;
        uint64            windowFrame{ 0 };
        uint64            capturedFrame{ 0 };
        const string_view windowLine       = StringUtil::trim( listLine[1] );
        const string_view capturedLine     = StringUtil::trim( listLine[2] );
        const bool        bMalformedHeader = windowLine.substr( 0, 7 ) != "window " || capturedLine.substr( 0, 9 ) != "captured " || StringUtil::parseUint64( windowLine.substr( 7 ), windowFrame ) == false ||
                                             StringUtil::parseUint64( capturedLine.substr( 9 ), capturedFrame ) == false || windowFrame == 0 || windowFrame > ProfilerScopeHistoryInternal::kMaxLoadedWindow;
        if ( bMalformedHeader )
            return false;

        vector<ScopeTrack> listTrack;
        for ( uint32 lineIndex = 3; lineIndex < listLine.size(); ++lineIndex )
        {
            const string_view line = StringUtil::trim( listLine[lineIndex] );
            if ( line.empty() )
                continue;
            const vector<string_view> listColumn = StringUtil::split( line, "\t", StringUtil::kSplitDropEmpty );
            uint64                    kind{ 0 };
            const bool                bMalformedTrackLine = listColumn.size() != 3 || StringUtil::parseUint64( listColumn[0], kind ) == false || kind > static_cast<uint64>( ProfilerScopeKind::Counter );
            if ( bMalformedTrackLine )
                return false;
            ScopeTrack track;
            track._name = string{ listColumn[1] };
            track._kind = static_cast<ProfilerScopeKind>( kind );
            track._listValue.reserve( windowFrame );
            const vector<string_view> listValue = StringUtil::split( listColumn[2], ",", StringUtil::kSplitDropEmpty );
            if ( listValue.size() != windowFrame )
                return false;
            for ( const string_view token : listValue )
            {
                float32 value{ 0.0f };
                if ( StringUtil::parseFloat( token, value ) == false )
                    return false;
                track._listValue.push_back( value );
            }
            listTrack.push_back( std::move( track ) );
        }
        // 값은 오래된 것부터 0번 항목에 놓였다 — 다음에 쓸 항목(가장 오래된 항목)이 0 이다.
        _listTrack.swap( listTrack );
        _windowFrame        = static_cast<uint32>( windowFrame );
        _writeIndex         = 0;
        _capturedFrameCount = capturedFrame;
        _lastProfilerFrame  = UINT64_MAX;
        _bLoadedCapture     = SW_TRUE;
        return true;
    }

    ProfilerScopeKind ProfilerScopeHistory::classifyScope( ProfileDevice device, bool bCounter )
    {
        if ( bCounter )
            return ProfilerScopeKind::Counter;
        return device == ProfileDevice::GPU ? ProfilerScopeKind::GPU : ProfilerScopeKind::CPU;
    }

    void ProfilerScopeHistory::fillRow( const ScopeTrack& track, uint32 frameOffset, vector<float32>& listSorted, ProfilerScopeRow& outRow ) const
    {
        outRow._name                = track._name;
        outRow._kind                = track._kind;
        constexpr float64 kNoSample = static_cast<float64>( ProfilerScopeHistoryInternal::kNoSample );
        outRow._last                = kNoSample;
        outRow._average             = kNoSample;
        outRow._p50                 = kNoSample;
        outRow._p99                 = kNoSample;
        outRow._max                 = kNoSample;

        // 가장 최근 항목은 다음에 쓸 항목의 바로 앞이다. 고른 프레임은 거기서 뒤로 간다.
        const uint32 offset    = MathUtil::min( frameOffset, _windowFrame - 1 );
        const uint32 lastIndex = ( _writeIndex + _windowFrame * 2 - 1 - offset ) % _windowFrame;
        outRow._last           = static_cast<float64>( track._listValue[lastIndex] );

        listSorted.clear();
        float64 sum{ 0.0 };
        for ( const float32 value : track._listValue )
        {
            if ( value < 0.0f )
                continue;
            listSorted.push_back( value );
            sum += static_cast<float64>( value );
        }
        outRow._sampleCount = static_cast<uint32>( listSorted.size() );
        if ( listSorted.empty() )
            return;
        VectorUtil::sort( listSorted );
        outRow._average = sum / static_cast<float64>( listSorted.size() );
        outRow._p50     = ProfilerScopeHistoryInternal::pickPercentile( listSorted, ProfilerScopeHistoryInternal::kMedianPercentile );
        outRow._p99     = ProfilerScopeHistoryInternal::pickPercentile( listSorted, ProfilerScopeHistoryInternal::kTailPercentile );
        outRow._max     = static_cast<float64>( listSorted.back() );
    }
} // namespace sw::editor
