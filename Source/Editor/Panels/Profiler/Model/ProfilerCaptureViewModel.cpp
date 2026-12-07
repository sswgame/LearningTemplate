#include "pch.h"

#include "Editor/Panels/Profiler/Model/ProfilerCaptureViewModel.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorUICommandQueueSubsystem.h"

#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw::editor
{
    ProfilerCaptureViewModel::ProfilerCaptureViewModel()
        : _scopeHistory{}
        , _rowQuery{}
        , _spikeThresholdMs{ 33.3f }
        , _bCollect{ SW_TRUE }
        , _bPauseOnSpike{ SW_FALSE }
        , _bCapturePaused{ SW_FALSE }
        , _bHoldsEnableRequest{ SW_FALSE }
    {
    }

    void ProfilerCaptureViewModel::update( FrameProfilerSubsystem& profiler )
    {
        // 탭과 무관하게 프레임마다 한 칸씩 담는다. 탭을 바꿔도 그래프가 끊기지 않는다.
        if ( _bCollect == SW_TRUE )
            holdEnableRequest( profiler );
        if ( _bCapturePaused == SW_FALSE && _scopeHistory.capture( profiler ) )
            pauseOnSpike();
    }

    void ProfilerCaptureViewModel::setCollect( FrameProfilerSubsystem& profiler, bool bCollect )
    {
        _bCollect = bCollect ? SW_TRUE : SW_FALSE;
        if ( bCollect )
            holdEnableRequest( profiler );
        else
            releaseProfiler( profiler );
    }

    void ProfilerCaptureViewModel::releaseProfiler( FrameProfilerSubsystem& profiler )
    {
        if ( _bHoldsEnableRequest == SW_FALSE )
            return;
        _bHoldsEnableRequest = SW_FALSE;
        profiler.removeEnableRequest();
    }

    void ProfilerCaptureViewModel::holdEnableRequest( FrameProfilerSubsystem& profiler )
    {
        if ( _bHoldsEnableRequest != SW_FALSE )
            return;
        _bHoldsEnableRequest = SW_TRUE;
        profiler.addEnableRequest();
    }

    void ProfilerCaptureViewModel::clear()
    {
        _scopeHistory.reset();
        _rowQuery._frameOffset = 0;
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
        SW_LOG_INFO_ID( "Profiler.CaptureLoaded", "Profiler capture loaded: %#", path.c_str() );
        return true;
    }

    AbsolutePath ProfilerCaptureViewModel::getCaptureFilePath()
    {
        return ProcessRoots::get()._saved.join( "Profiler" ).join( "ProfilerCapture.txt" );
    }

    void ProfilerCaptureViewModel::setSort( ProfilerSortColumn column, SortOrder order )
    {
        _rowQuery._sortColumn = column;
        _rowQuery._sortOrder  = order;
    }

    void ProfilerCaptureViewModel::makeRows( ProfilerScopeKind kind, string_view filterText, vector<ProfilerScopeRow>& outListRow )
    {
        _rowQuery._kind       = kind;
        _rowQuery._filterText = string{ filterText };
        _scopeHistory.makeRows( _rowQuery, outListRow );
    }

    void ProfilerCaptureViewModel::pauseOnSpike()
    {
        float32    frameMicro{ 0.0f };
        const bool bHasFrame = _scopeHistory.readValue( ProfileKey::kGameFrame.c_str(), 0, frameMicro );
        const bool bSpike    = bHasFrame && frameMicro >= _spikeThresholdMs * constant::time::kMicrosecondsPerMillisecond;
        if ( _bPauseOnSpike == SW_FALSE || bSpike == false )
            return;
        _bCapturePaused        = SW_TRUE;
        _rowQuery._frameOffset = 0;
        if ( EditorPlaySessionSubsystem::getUIState().isPlaying() )
            EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::make( EditorUICommandKind::Pause ) ); // 이 UI 프레임 뒤 게임 틱 시작에 적용된다(UI 출력 계약)
        SW_LOG_INFO_ID( "Profiler.SpikePaused", "Profiler paused on a spike: GT.Frame %# ms (threshold %# ms)", Fmt( static_cast<float64>( frameMicro ) / constant::time::kMicrosecondsPerMillisecond, Format().precision( 2 ) ),
                        Fmt( static_cast<float64>( _spikeThresholdMs ), Format().precision( 1 ) ) );
    }

    const FrameProfilerSubsystem* ProfilerCaptureViewModel::findProfiler()
    {
        return editor::findSubsystem<FrameProfilerSubsystem>();
    }
} // namespace sw::editor
