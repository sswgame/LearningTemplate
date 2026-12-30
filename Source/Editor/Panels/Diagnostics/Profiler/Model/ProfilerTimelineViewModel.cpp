#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerTimelineViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerCaptureViewModel.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

namespace sw::editor
{
    ProfilerTimelineViewModel::ProfilerTimelineViewModel()
        : _pNameSource{ nullptr }
        , _listThread{}
        , _listRect{}
        , _listLaneCount{}
        , _listFrameBegin{}
        , _windowBegin{ 0 }
        , _windowEnd{ 0 }
        , _viewBegin{ 0 }
        , _viewEnd{ 0 }
        , _callTree{}
        , _listCallFrame{}
        , _listCallFrameBegin{}
        , _callTreeFrameEnd{ 0 }
        , _callTreeOrderTime{ MonotonicNanoseconds::min() }
        , _frameCount{ 4 }
        , _bTimelineFrozen{ SW_FALSE }
        , _bTimelineZoomed{ SW_FALSE }
        , _bCallTreeFrozen{ SW_FALSE }
        , _bLoadedTrace{ SW_FALSE }
        , _bSelectTimelineTab{ SW_FALSE }
        , _bDrawStale{ SW_TRUE }
        , _loadedTrace{}
        , _listDraw{}
        , _listLoadedFrameDraw{}
        , _traceStatus{}
        , _traceSearch{}
        , _traceSearchMatched{ 0 }
        , _drawShift{ 0 }
    {
    }

    FrameProfilerSubsystem& ProfilerTimelineViewModel::getFrameProfiler()
    {
        return editor::EditorSubsystem::getSubsystem<FrameProfilerSubsystem>(); // 필수 서비스: 없으면 버그
    }

    bool ProfilerTimelineViewModel::isRecording()
    {
        return getFrameProfiler().getTimeline().isRecording();
    }

    void ProfilerTimelineViewModel::toggleRecording( ProfilerCaptureViewModel& inoutCapture, ProfilerRecordingView view )
    {
        toggleRecordingWith( getFrameProfiler(), inoutCapture, view );
    }

    void ProfilerTimelineViewModel::collect()
    {
        const FrameProfilerSubsystem& profiler = getFrameProfiler();
        _pNameSource                           = &profiler;
        collect( profiler.getTimeline() );
    }

    void ProfilerTimelineViewModel::updateCallTree()
    {
        const FrameProfilerSubsystem& profiler = getFrameProfiler();
        _pNameSource                           = &profiler;
        updateCallTreeFrom( profiler.getTimeline(), MonotonicClock::now() );
    }

    const utf8* ProfilerTimelineViewModel::findSlotName( uint32 slot ) const
    {
        if ( slot >= kLoadedSlotBase )
        {
            const vector<string>* pListLoadedSlotName = getLoadedSlotNames();
            const size_t          loadedIndex         = slot - kLoadedSlotBase;
            return ( pListLoadedSlotName != nullptr && loadedIndex < pListLoadedSlotName->size() ) ? ( *pListLoadedSlotName )[loadedIndex].c_str() : nullptr;
        }
        return _pNameSource != nullptr ? _pNameSource->findScopeName( slot ) : nullptr;
    }

    optional<uint32> ProfilerTimelineViewModel::countRecentThreads( uint32 frameCount )
    {
        const FrameProfilerSubsystem* pProfiler = editor::EditorSubsystem::findSubsystem<FrameProfilerSubsystem>(); // 감시 값은 셸 없는 실행에서도 읽힌다 — 없음은 부르는 쪽이 알린다
        if ( pProfiler == nullptr )
            return nullopt;
        return pProfiler->getTimeline().countActiveThreads( frameCount );
    }

    void ProfilerTimelineViewModel::setFrameCount( uint32 frameCount )
    {
        _frameCount      = frameCount;
        _bTimelineZoomed = SW_FALSE;
    }

    void ProfilerTimelineViewModel::toggleRecordingWith( FrameProfilerSubsystem& profiler, ProfilerCaptureViewModel& inoutCapture, ProfilerRecordingView view )
    {
        ProfilerTimeline& timeline   = profiler.getTimeline();
        const bool        bRecording = timeline.isRecording();
        if ( bRecording == false )
        {
            if ( view == ProfilerRecordingView::Timeline )
                beginTimelineRecording( timeline );
            else
                beginCallTreeRecording( timeline );
            inoutCapture.setCollect( profiler, true );
        }
        timeline.setRecording( bRecording == false );
    }

    void ProfilerTimelineViewModel::beginTimelineRecording( ProfilerTimeline& timeline )
    {
        timeline.clear();
        _bTimelineZoomed = SW_FALSE;
    }

    void ProfilerTimelineViewModel::followWindow()
    {
        if ( _bTimelineZoomed == SW_FALSE || _viewEnd <= _viewBegin )
        {
            _viewBegin = _windowBegin;
            _viewEnd   = _windowEnd;
        }
    }

    void ProfilerTimelineViewModel::collect( const ProfilerTimeline& timeline )
    {
        const bool bHadLive = _listThread.empty() == false;
        if ( _bTimelineFrozen == SW_FALSE && timeline.collectRecentFrames( _frameCount, _listThread, _windowBegin, _windowEnd ) == false )
            _listThread.clear();
        followWindow();
        composeDraw( _bTimelineFrozen == SW_FALSE && ( bHadLive || _listThread.empty() == false ) );
        _listFrameBegin.clear();
        if ( getDrawThreads().empty() )
            return;
        timeline.collectFrameBegins( _viewBegin, _viewEnd, _listFrameBegin );
        if ( _bLoadedTrace == SW_TRUE )
        {
            for ( const uint64 frameBegin : _listLoadedFrameDraw )
            {
                if ( _viewBegin <= frameBegin && frameBegin <= _viewEnd )
                    _listFrameBegin.push_back( frameBegin );
            }
        }
    }

    const vector<ProfilerTimelineThread>& ProfilerTimelineViewModel::getDrawThreads() const
    {
        return _bLoadedTrace == SW_TRUE ? _listDraw : _listThread;
    }

    const vector<string>* ProfilerTimelineViewModel::getLoadedSlotNames() const
    {
        return _bLoadedTrace == SW_TRUE ? &_loadedTrace._listSlotName : nullptr;
    }

    void ProfilerTimelineViewModel::layout( float32 trackWidth )
    {
        const vector<ProfilerTimelineThread>& listThread = getDrawThreads();
        ProfilerTimelineLayout::layoutRects( listThread, _viewBegin, _viewEnd, trackWidth, _listRect, _listLaneCount );
        // 검색어가 없으면 모두 맞는다 — 사각형이 수천 개라 이름을 찾지 않는다
        const EditorListFilter filter{ _traceSearch.view() };
        if ( filter.isActive() == false )
        {
            _traceSearchMatched = static_cast<uint32>( _listRect.size() ); // `layoutRects` 의 `_bMatched` 기본값이 SW_TRUE 다
            return;
        }
        _traceSearchMatched = 0;
        for ( ProfilerTimelineRect& rect : _listRect )
        {
            const utf8* pName = findSlotName( listThread[rect._threadIndex]._listEvent[rect._eventIndex]._slot );
            rect._bMatched    = filter.matches( pName != nullptr ? string_view{ pName } : string_view{} ) ? SW_TRUE : SW_FALSE;
            if ( rect._bMatched == SW_TRUE )
                ++_traceSearchMatched;
        }
    }

    void ProfilerTimelineViewModel::zoom( float32 pivotX, float32 trackWidth, float32 factor )
    {
        ProfilerTimelineLayout::zoom( _viewBegin, _viewEnd, pivotX, trackWidth, factor, _windowBegin, _windowEnd );
        _bTimelineZoomed = SW_TRUE;
    }

    void ProfilerTimelineViewModel::pan( float32 deltaPixels, float32 trackWidth )
    {
        ProfilerTimelineLayout::pan( _viewBegin, _viewEnd, deltaPixels, trackWidth, _windowBegin, _windowEnd );
        _bTimelineZoomed = SW_TRUE;
    }

    void ProfilerTimelineViewModel::saveTrace() const
    {
        const DevCommandResult saved = ProfilerTraceFile::saveRecentFrames( getFrameProfiler(), _frameCount, {}, ProfilerTraceMeta::makeCurrent( "Editor" ) );
        if ( saved.has_value() )
            SW_LOG_INFO_ID( "Profiler.TimelineTrace", "Timeline trace: %#", *saved );
        else
            SW_LOG_WARNING_ID( "ProfilerTimelineViewModel.TimelineTraceNotSaved", "Timeline trace not saved: %#", saved.error()._reason );
    }

    bool ProfilerTimelineViewModel::loadTraceFile( const AbsolutePath& path )
    {
        expected<ProfilerLoadedTrace> loaded = ProfilerTraceFile::loadTraceFile( path );
        if ( loaded.has_value() == false )
        {
            _traceStatus = SW_LOCKEYFORMAT( "EdStatus", "TraceLoadFailed", TextArgumentList().addText( "reason", StringUtil::toString( loaded.error() ) ) );
            SW_LOG_WARNING_ID( "ProfilerTimelineViewModel.TraceNotLoaded", "Trace not loaded: %#", _traceStatus );
            return false;
        }
        _loadedTrace     = std::move( *loaded );
        _bLoadedTrace    = SW_TRUE;
        _bTimelineZoomed = SW_FALSE;
        _bDrawStale      = SW_TRUE;
        _traceStatus     = SW_LOCKEYFORMAT( "EdStatus", "TraceLoaded", TextArgumentList().addText( "file", PathUtil::getFileNamePart( path.str() ) ).addInteger( "threadCount", static_cast<int64>( _loadedTrace._listThread.size() ) ).addInteger( "scopeCount", static_cast<int64>( _loadedTrace._listSlotName.size() ) ) );
        SW_LOG_INFO_ID( "ProfilerTimelineViewModel.TraceLoaded", "Trace loaded: %#", _traceStatus );
        return true;
    }

    bool ProfilerTimelineViewModel::loadLatestTrace()
    {
        const AbsolutePath path = ProfilerTraceFile::findLatestTraceFile();
        if ( path.empty() )
        {
            _traceStatus = SW_LOCKEY( "EdStatus", "TraceNotFound" );
            return false;
        }
        return loadTraceFile( path );
    }

    void ProfilerTimelineViewModel::unloadTrace()
    {
        _bLoadedTrace    = SW_FALSE;
        _loadedTrace     = ProfilerLoadedTrace{};
        _bTimelineZoomed = SW_FALSE;
        _bDrawStale      = SW_TRUE;
    }

    bool ProfilerTimelineViewModel::takeTimelineTabRequest()
    {
        const bool bRequested = _bSelectTimelineTab == SW_TRUE;
        _bSelectTimelineTab   = SW_FALSE;
        return bRequested;
    }

    void ProfilerTimelineViewModel::composeDraw( bool bLiveChanged )
    {
        if ( _bLoadedTrace == SW_FALSE )
        {
            _listDraw.clear();
            _listLoadedFrameDraw.clear();
            return;
        }
        // 살아 있는 기록이 있으면 불러온 트레이스의 첫 시각을 그 구간 시작에 맞춘다. 둘은 다른 프로세스의 단조 시계라 절대 시각으로는 겹칠 수 없다.
        const bool   bLive    = _listThread.empty() == false;
        const uint64 anchor   = bLive ? _windowBegin : _loadedTrace._beginNanos;
        const int64  shift    = static_cast<int64>( anchor ) - static_cast<int64>( _loadedTrace._beginNanos );
        const uint64 shiftEnd = static_cast<uint64>( static_cast<int64>( _loadedTrace._endNanos ) + shift );
        // 그릴 목록은 살아 있는 기록이 바뀌었거나 맞춘 시각이 달라졌을 때만 다시 짓는다. 불러온 트레이스만 보는 동안 프레임마다 사건 전체를 베꼈다.
        const bool bRebuild = bLiveChanged || _bDrawStale == SW_TRUE || shift != _drawShift;
        if ( bRebuild )
            rebuildDraw( shift );
        if ( bLive == false )
        {
            _windowBegin = anchor;
            _windowEnd   = shiftEnd;
            followWindow();
        }
        else if ( _windowEnd < shiftEnd && _bTimelineZoomed == SW_FALSE )
        {
            // 불러온 쪽이 더 길면 보이는 범위를 넓혀 둘 다 보이게 한다.
            _viewEnd = shiftEnd;
        }
    }

    void ProfilerTimelineViewModel::rebuildDraw( int64 shift )
    {
        _drawShift  = shift;
        _bDrawStale = SW_FALSE;
        _listLoadedFrameDraw.clear();
        _listDraw = _listThread;
        for ( const ProfilerTimelineThread& source : _loadedTrace._listThread )
        {
            ProfilerTimelineThread                   copy;
            StringBuilder<constant::buffer::kMax256> nameBuilder;
            nameBuilder.appendFormat( "[loaded] %#", source._name );
            copy._name = nameBuilder.toString();
            copy._listEvent.reserve( source._listEvent.size() );
            for ( ProfilerTimelineEvent event : source._listEvent )
            {
                event._beginNanos = static_cast<uint64>( static_cast<int64>( event._beginNanos ) + shift );
                event._endNanos   = static_cast<uint64>( static_cast<int64>( event._endNanos ) + shift );
                event._slot += kLoadedSlotBase;
                copy._listEvent.push_back( event );
            }
            _listDraw.push_back( std::move( copy ) );
        }
        for ( const uint64 frameBegin : _loadedTrace._listFrameBegin )
        {
            _listLoadedFrameDraw.push_back( static_cast<uint64>( static_cast<int64>( frameBegin ) + shift ) );
        }
    }

    void ProfilerTimelineViewModel::beginCallTreeRecording( ProfilerTimeline& timeline )
    {
        timeline.clear();
        _callTree.reset( _frameCount );
        _callTreeFrameEnd = 0;
    }

    void ProfilerTimelineViewModel::updateCallTreeFrom( const ProfilerTimeline& timeline, MonotonicNanoseconds now )
    {
        // 프레임 수는 Timeline 탭과 같이 쓴다. 창 크기가 바뀌었으면 처음부터 다시 채운다.
        if ( _callTree.getFrameCapacity() != _frameCount )
        {
            _callTree.reset( _frameCount );
            _callTreeFrameEnd = 0;
        }
        if ( _bCallTreeFrozen == SW_TRUE )
            return;
        // 지난번 뒤로 끝난 프레임을 하나씩 더한다 — 두 그리기 사이에 여럿 끝났어도 빠뜨리지 않는다. 마지막 시작은 지금 도는 프레임이라 끝이 없다.
        // 창보다 많이 밀렸으면(처음 · 오래 그리지 않았다) 창 크기만큼만 더한다 — 앞 것은 `addFrame` 이 곧 빼므로 헛일이다.
        timeline.collectFrameBegins( _callTreeFrameEnd, std::numeric_limits<uint64>::max(), _listCallFrameBegin );
        const size_t beginCount = _listCallFrameBegin.size();
        const size_t firstBegin = beginCount > size_t{ _frameCount } + 1 ? beginCount - _frameCount - 1 : 0;
        for ( size_t beginIndex = firstBegin; beginIndex + 1 < beginCount; ++beginIndex )
        {
            timeline.collectSpan( _listCallFrameBegin[beginIndex], _listCallFrameBegin[beginIndex + 1], _listCallFrame );
            _callTree.addFrame( _listCallFrame );
            _callTreeFrameEnd = _listCallFrameBegin[beginIndex + 1];
        }
        const bool bOrderDue            = now - _callTreeOrderTime >= kCallTreeOrderInterval;
        const bool bFirstRootsAvailable = _callTree.getRoots().empty() && _callTree.getFrameCount() > 0;
        if ( bOrderDue || bFirstRootsAvailable )
        {
            _callTree.refreshOrder();
            _callTreeOrderTime = now;
        }
    }

    namespace
    {
        /** @brief 범위를 한도 안으로 옮깁니다. 범위가 한도보다 넓으면 한도 전체입니다. */
        void clampRange( uint64& inoutBegin, uint64& inoutEnd, uint64 limitBegin, uint64 limitEnd )
        {
            const uint64 limitSpan = limitEnd > limitBegin ? limitEnd - limitBegin : 0;
            const uint64 span      = inoutEnd > inoutBegin ? inoutEnd - inoutBegin : 0;
            if ( span >= limitSpan )
            {
                inoutBegin = limitBegin;
                inoutEnd   = limitEnd;
                return;
            }
            if ( inoutBegin < limitBegin )
            {
                inoutBegin = limitBegin;
                inoutEnd   = limitBegin + span;
            }
            if ( inoutEnd > limitEnd )
            {
                inoutEnd   = limitEnd;
                inoutBegin = limitEnd - span;
            }
        }
    } // namespace

    float32 ProfilerTimelineLayout::computeX( uint64 nanos, uint64 visibleBegin, uint64 visibleEnd, float32 width )
    {
        if ( visibleEnd <= visibleBegin )
            return 0.0f;
        const float64 offset = static_cast<float64>( nanos ) - static_cast<float64>( visibleBegin );
        const float64 span   = static_cast<float64>( visibleEnd - visibleBegin );
        return static_cast<float32>( offset / span * static_cast<float64>( width ) );
    }

    void ProfilerTimelineLayout::layoutRects( const vector<ProfilerTimelineThread>& listThread, uint64 visibleBegin, uint64 visibleEnd, float32 width,
                                              vector<ProfilerTimelineRect>& outListRect, vector<uint16>& outListLaneCount )
    {
        outListRect.clear();
        outListLaneCount.assign( listThread.size(), 1 );
        if ( visibleEnd <= visibleBegin || width <= 0.0f )
            return;

        for ( uint32 threadIndex = 0; threadIndex < static_cast<uint32>( listThread.size() ); ++threadIndex )
        {
            const vector<ProfilerTimelineEvent>& listEvent = listThread[threadIndex]._listEvent;
            for ( uint32 eventIndex = 0; eventIndex < static_cast<uint32>( listEvent.size() ); ++eventIndex )
            {
                const ProfilerTimelineEvent& event = listEvent[eventIndex];
                outListLaneCount[threadIndex]      = MathUtil::max( outListLaneCount[threadIndex], static_cast<uint16>( event._depth + 1 ) );
                const bool bOutside                = event._endNanos <= visibleBegin || event._beginNanos >= visibleEnd;
                if ( bOutside )
                    continue;
                ProfilerTimelineRect rect;
                rect._x0          = MathUtil::max( 0.0f, computeX( event._beginNanos, visibleBegin, visibleEnd, width ) );
                rect._x1          = MathUtil::min( width, computeX( event._endNanos, visibleBegin, visibleEnd, width ) );
                rect._x1          = MathUtil::max( rect._x1, MathUtil::min( width, rect._x0 + kMinRectWidthPixels ) );
                rect._threadIndex = threadIndex;
                rect._eventIndex  = eventIndex;
                rect._depth       = event._depth;
                rect._bShowsLabel = ( rect._x1 - rect._x0 ) >= kMinLabelWidthPixels ? SW_TRUE : SW_FALSE;
                outListRect.push_back( rect );
            }
        }
    }

    void ProfilerTimelineLayout::zoom( uint64& inoutBegin, uint64& inoutEnd, float32 pivotX, float32 width, float32 factor, uint64 limitBegin, uint64 limitEnd )
    {
        const bool bInvalidZoomInputs = inoutEnd <= inoutBegin || width <= 0.0f || factor <= 0.0f;
        if ( bInvalidZoomInputs )
            return;
        const float64 span      = static_cast<float64>( inoutEnd - inoutBegin );
        const float64 pivotT    = MathUtil::clamp( static_cast<float64>( pivotX ) / static_cast<float64>( width ), 0.0, 1.0 );
        const float64 pivotTime = static_cast<float64>( inoutBegin ) + span * pivotT;
        const float64 newSpan   = MathUtil::max( span * static_cast<float64>( factor ), static_cast<float64>( kMinSpanNanos ) );
        const float64 newBegin  = MathUtil::max( 0.0, pivotTime - newSpan * pivotT );
        inoutBegin              = static_cast<uint64>( newBegin );
        inoutEnd                = static_cast<uint64>( newBegin + newSpan );
        clampRange( inoutBegin, inoutEnd, limitBegin, limitEnd );
    }

    void ProfilerTimelineLayout::pan( uint64& inoutBegin, uint64& inoutEnd, float32 deltaPixels, float32 width, uint64 limitBegin, uint64 limitEnd )
    {
        if ( inoutEnd <= inoutBegin || width <= 0.0f )
            return;
        const float64 span       = static_cast<float64>( inoutEnd - inoutBegin );
        const float64 deltaNanos = -static_cast<float64>( deltaPixels ) / static_cast<float64>( width ) * span;
        const float64 newBegin   = MathUtil::max( 0.0, static_cast<float64>( inoutBegin ) + deltaNanos );
        inoutBegin               = static_cast<uint64>( newBegin );
        inoutEnd                 = static_cast<uint64>( newBegin + span );
        clampRange( inoutBegin, inoutEnd, limitBegin, limitEnd );
    }
} // namespace sw::editor
