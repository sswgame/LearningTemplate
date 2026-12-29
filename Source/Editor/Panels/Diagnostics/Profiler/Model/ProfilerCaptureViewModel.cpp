#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/Model/ProfilerCaptureViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 캡처 파일 경로(`Profiler/ProfilerCapture.txt`)입니다. */
        AbsolutePath getCaptureFilePath()
        {
            return ProcessRoots::get()._output.join( "Profiler" ).join( "ProfilerCapture.txt" );
        }
    } // namespace

    ProfilerCaptureViewModel::ProfilerCaptureViewModel()
        : ProfilerCaptureViewModel{ ClockReference::realTime() }
    {
    }

    ProfilerCaptureViewModel::ProfilerCaptureViewModel( ClockReference clock )
        : _scopeHistory{}
        , _rowQuery{}
        , _builtQuery{}
        , _rows{}
        , _builtFrameCount{ 0 }
        , _clock{ clock }
        , _builtTime{}
        , _spikeThresholdMs{ 33.3f }
        , _bCollect{ SW_TRUE }
        , _bPauseOnSpike{ SW_FALSE }
        , _bCapturePaused{ SW_FALSE }
        , _bRowsStale{ SW_TRUE }
    {
    }

    void ProfilerCaptureViewModel::update( FrameProfilerSubsystem& profiler )
    {
        // 탭과 무관하게 프레임마다 한 칸씩 담는다. 탭을 바꿔도 그래프가 끊기지 않는다.
        if ( _bCollect == SW_TRUE )
            _enableRequest.set( profiler, true );
        if ( _bCapturePaused == SW_FALSE && _scopeHistory.capture( profiler ) )
            pauseOnSpike();
    }

    void ProfilerCaptureViewModel::setCollect( FrameProfilerSubsystem& profiler, bool bCollect )
    {
        _bCollect = bCollect ? SW_TRUE : SW_FALSE;
        _enableRequest.set( profiler, bCollect );
    }

    void ProfilerCaptureViewModel::releaseProfiler( FrameProfilerSubsystem& profiler )
    {
        _enableRequest.set( profiler, false );
    }

    void ProfilerCaptureViewModel::clear()
    {
        _scopeHistory.reset();
        _rowQuery._frameOffset = 0;
        _bRowsStale            = SW_TRUE;
    }

    void ProfilerCaptureViewModel::resume()
    {
        _bCapturePaused        = SW_FALSE;
        _rowQuery._frameOffset = 0;
    }

    bool ProfilerCaptureViewModel::saveCapture() const
    {
        const AbsolutePath path = getCaptureFilePath();
        if ( _scopeHistory.saveToFile( path ) )
        {
            SW_LOG_INFO_ID( "ProfilerCaptureViewModel.ProfilerCaptureSaved", "Profiler capture saved: %#", path.c_str() );
            return true;
        }
        SW_LOG_WARNING_ID( "ProfilerCaptureViewModel.ProfilerCaptureCouldNot", "Profiler capture could not be saved: %#", path.c_str() );
        return false;
    }

    bool ProfilerCaptureViewModel::loadCapture()
    {
        const AbsolutePath path = getCaptureFilePath();
        if ( _scopeHistory.loadFromFile( path ) == false )
        {
            SW_LOG_WARNING_ID( "ProfilerCaptureViewModel.ProfilerCaptureCouldNot2", "Profiler capture could not be loaded: %#", path.c_str() );
            return false;
        }
        _bCapturePaused        = SW_TRUE; // 연 캡처를 보는 동안 새 프레임이 덮어쓰지 않게 한다
        _rowQuery._frameOffset = 0;
        _bRowsStale            = SW_TRUE;
        SW_LOG_INFO_ID( "Profiler.CaptureLoaded", "Profiler capture loaded: %#", path.c_str() );
        return true;
    }

    void ProfilerCaptureViewModel::setSort( float64 ProfilerScopeRow::* pSortValue, SortOrder order )
    {
        _rowQuery._pSortValue = pSortValue;
        _rowQuery._sortOrder  = order;
    }

    const vector<ProfilerScopeRow>& ProfilerCaptureViewModel::syncRows( ProfilerScopeType type, string_view filterText )
    {
        _rowQuery._type = type;
        if ( string_view{ _rowQuery._filterText } != filterText )
            _rowQuery._filterText = string{ filterText };
        const uint64               frameCount = _scopeHistory.getCapturedFrameCount();
        const MonotonicNanoseconds now        = _clock.now();
        const bool                 bSameQuery = _bRowsStale == SW_FALSE && _builtQuery == _rowQuery;
        const bool                 bWaiting   = _bCapturePaused == SW_FALSE && now - _builtTime < kRowRefreshInterval;
        const bool                 bKeepRows  = bSameQuery && ( _builtFrameCount == frameCount || bWaiting );
        if ( bKeepRows )
            return _rows;
        _scopeHistory.makeRows( _rowQuery, _rows );
        _builtQuery      = _rowQuery;
        _builtFrameCount = frameCount;
        _builtTime       = now;
        _bRowsStale      = SW_FALSE;
        return _rows;
    }

    void ProfilerCaptureViewModel::pauseOnSpike()
    {
        if ( _bPauseOnSpike == SW_FALSE )
            return; // 꺼져 있으면 프레임마다 구간 이름을 찾지 않는다
        float32    frameMicro{ 0.0f };
        const bool bHasFrame = _scopeHistory.readValue( ProfileKey::kGameFrame.c_str(), 0, frameMicro );
        const bool bSpike    = bHasFrame && frameMicro >= _spikeThresholdMs * constant::time::kMicrosecondsPerMillisecond;
        if ( bSpike == false )
            return;
        _bCapturePaused        = SW_TRUE;
        _rowQuery._frameOffset = 0;
        if ( EditorPlaySessionSubsystem::getUIState().isPlaying() )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::make( EditorUICommandType::Pause ) ); // 이 UI 프레임 뒤 게임 틱 시작에 적용된다(UI 출력 계약)
        SW_LOG_INFO_ID( "Profiler.SpikePaused", "Profiler paused on a spike: GT.Frame %# ms (threshold %# ms)", Fmt( static_cast<float64>( frameMicro ) / constant::time::kMicrosecondsPerMillisecond, Format().precision( 2 ) ),
                        Fmt( static_cast<float64>( _spikeThresholdMs ), Format().precision( 1 ) ) );
    }

    FrameProfilerSubsystem& ProfilerCaptureViewModel::getFrameProfiler()
    {
        return editor::EditorSubsystem::getSubsystem<FrameProfilerSubsystem>(); // 필수 서비스: 없으면 버그
    }
} // namespace sw::editor
