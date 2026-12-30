#include "pch.h"

#include "Dev/Tools/Profiling/TraceRecorder.h"

#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/ProfilerTimeline.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/Duration.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Profiling/ProfilerTraceFile.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    namespace
    {
        constexpr int32 kMicrosecondsPerTenthMillisecond = 100;

        /** @brief 느린 틱 저장 사이의 최소 간격입니다. 저장 자체가 틱을 늦추므로 연달아 잡지 않습니다. */
        constexpr Duration kSlowFrameCooldown = Duration::fromSeconds( 30 );
    } // namespace

    bool TraceRecorder::TimelineHold::hold( FrameProfilerSubsystem& profiler )
    {
        _request.set( profiler, true ); // 스코프가 시계를 읽어야 사건이 쌓인다
        if ( profiler.getTimeline().isRecording() )
            return true;
        profiler.getTimeline().setRecording( true );
        _bStarted = SW_TRUE;
        return false;
    }

    void TraceRecorder::TimelineHold::release( FrameProfilerSubsystem& profiler )
    {
        if ( _bStarted == SW_TRUE )
            profiler.getTimeline().setRecording( false );
        _bStarted = SW_FALSE;
        _request.set( profiler, false );
    }

    TraceRecorder::TraceRecorder( FrameProfilerSubsystem& profiler )
        : _profiler{ profiler }
        , _longCapture{}
        , _longCaptureRequest{}
        , _slowFramesUntilSave{ 0 }
        , _slowCooldownEnd{}
        , _slowBeginNanos{ 0 }
        , _slowEndNanos{ 0 }
        , _slowSavedFileCount{ 0 }
        , _slowTimeline{}
    {
    }

    DevCommandResult TraceRecorder::startRecording( Duration length, const AbsolutePath& path, uint32 budget )
    {
        if ( isRecording() )
            return DevCommandFailure::make( "a trace recording is already running" );
        _longCaptureRequest.set( _profiler, true ); // 스코프가 시계를 읽어야 사건이 쌓인다
        _profiler.getTimeline().beginLongCapture( budget == 0 ? kDefaultEventBudgetPerThread : budget );
        const bool  bTimed = length > Duration::zero();
        LongCapture capture{};
        capture._end  = bTimed ? optional<MonotonicNanoseconds>{ MonotonicClock::now() + length } : nullopt;
        capture._path = path;
        _longCapture  = std::move( capture );
        if ( bTimed )
            return DevCommandReply::okFormat( "recording %# s - the file is written when it ends", static_cast<int64>( length.toSeconds() ) );
        return DevCommandReply::ok( "recording until finished" );
    }

    void TraceRecorder::updateRecording()
    {
        if ( _longCapture.has_value() == false || _longCapture->_end.has_value() == false )
            return;
        if ( MonotonicClock::now() < *_longCapture->_end )
            return;
        (void)finishRecording(); // 결과는 finishRecording 이 로그로 남긴다
    }

    bool TraceRecorder::finishRecording()
    {
        if ( _longCapture.has_value() == false )
            return false;
        const AbsolutePath requestedPath = _longCapture->_path;
        ProfilerTimeline&  timeline      = _profiler.getTimeline();
        timeline.endLongCapture();
        _longCapture.reset();
        _longCaptureRequest.set( _profiler, false );

        vector<ProfilerTimelineThread> listThread;
        vector<uint64>                 listFrameBegin;
        bool                           bTruncated = false;
        if ( timeline.collectLongCapture( listThread, listFrameBegin, bTruncated ) == false )
        {
            SW_LOG_WARNING_ID( "TraceRecorder.TraceRecordingEndedNo", "Trace recording ended with no events" );
            return false;
        }
        ProfilerTraceMeta meta = ProfilerTraceMeta::makeCurrent( ProfilerTraceFile::getProcessName() );
        meta._bTruncated       = bTruncated;

        const AbsolutePath     savedPath = requestedPath.empty() ? ProfilerTraceFile::makeDefaultPath( "trace", meta._wallUnixMilliseconds ) : requestedPath;
        const DevCommandResult written   = ProfilerTraceFile::writeTraceFile( _profiler, savedPath, listThread, listFrameBegin, meta );
        if ( written.has_value() == false )
        {
            SW_LOG_ERROR_ID( "TraceRecorder.TraceRecordingCouldNot", "Trace recording could not be written: %#", written.error()._reason );
            return false;
        }
        SW_LOG_INFO_ID( "TraceRecorder.TraceRecordingSavedThreads", "Trace recording saved %# (%# threads, %# frame marks%#)", savedPath.str(), listThread.size(), listFrameBegin.size(),
                        bTruncated ? ", TRUNCATED" : "" );
        return true;
    }

    void TraceRecorder::updateSlowFrameCapture( int32 budgetMilliseconds, uint64 frameBeginNanos, uint64 frameEndNanos )
    {
        if ( budgetMilliseconds <= 0 )
        {
            stopSlowFrameCapture();
            return;
        }
        // 링 버퍼가 돌고 있어야 넘긴 틱의 앞을 저장할 수 있다. 방금 켰으면 이번 틱은 담겨 있지 않다.
        if ( _slowTimeline.hold( _profiler ) == false )
            return;

        if ( _slowFramesUntilSave > 0 )
        {
            if ( --_slowFramesUntilSave > 0 )
                return;
            ProfilerTraceMeta                        meta      = ProfilerTraceMeta::makeCurrent( ProfilerTraceFile::getProcessName() );
            const uint64                             tickMicro = ( _slowEndNanos - _slowBeginNanos ) / constant::time::kNanosecondsPerMicrosecond;
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "Slow tick %#.%# ms", tickMicro / constant::time::kMicrosecondsPerMillisecond, ( tickMicro % constant::time::kMicrosecondsPerMillisecond ) / kMicrosecondsPerTenthMillisecond );
            meta._listMarker.push_back( { textBuilder.toString(), _slowBeginNanos } );
            const AbsolutePath     path  = ProfilerTraceFile::makeDefaultPath( "slowtick", meta._wallUnixMilliseconds );
            const DevCommandResult saved = ProfilerTraceFile::saveRecentFrames( _profiler, ProfilerTimeline::kFrameCapacity - 1, path, meta );
            if ( saved.has_value() )
            {
                ++_slowSavedFileCount;
                SW_LOG_WARNING_ID( "TraceRecorder.SlowTickUsBudget", "Slow tick %# us (budget %# ms) - trace saved %#", tickMicro, budgetMilliseconds, path.str() );
            }
            else
            {
                SW_LOG_WARNING_ID( "TraceRecorder.SlowTickUsTrace", "Slow tick %# us - trace not saved: %#", tickMicro, saved.error()._reason );
            }
            // 저장 자체가 이 틱을 늦췄다 — 쿨다운은 저장이 끝난 뒤부터 센다.
            _slowCooldownEnd = MonotonicClock::now() + kSlowFrameCooldown;
            return;
        }

        const uint64 budgetNanos = static_cast<uint64>( budgetMilliseconds ) * static_cast<uint64>( constant::time::kNanosecondsPerMillisecond );
        if ( frameEndNanos <= frameBeginNanos || frameEndNanos - frameBeginNanos <= budgetNanos )
            return;
        if ( _slowSavedFileCount >= kSlowFrameMaxFileCount || MonotonicClock::now() < _slowCooldownEnd )
            return;
        _slowBeginNanos      = frameBeginNanos;
        _slowEndNanos        = frameEndNanos;
        _slowFramesUntilSave = kSlowFrameFramesAfter;
    }

    void TraceRecorder::stopSlowFrameCapture()
    {
        _slowFramesUntilSave = 0; // 남기면 다시 켤 때 옛 틱을 저장한다
        _slowTimeline.release( _profiler );
    }

    void TraceRecorder::startExitCapture( const AbsolutePath& path )
    {
        _profiler.enableForProcess(); // 스코프가 시계를 읽어야 사건이 쌓인다. 종료까지 담으므로 단계 사이 되돌리기에도 남는다
        _profiler.getTimeline().setRecording( true );
        // 기동 자체를 첫 구간으로 연다 — 프레임을 몇 번 돌았는지와 상관없이 종료 저장에 구간이 생긴다(finishExitCapture 가 닫는다)
        _profiler.getTimeline().recordFrameBegin( static_cast<uint64>( MonotonicClock::now().count() ) );
        SW_LOG_INFO_ID( "TraceRecorder.TimelineRecordingTraceSaved", "Timeline recording on - the trace is saved to %# on exit", path.str() );
    }

    void TraceRecorder::finishExitCapture( const AbsolutePath& path )
    {
        // 마지막 프레임부터 종료까지를 닫는다 — 구간의 끝은 마지막 프레임 시작이라, 닫지 않으면 마지막 프레임과 종료 사건이 빠지고
        // 접속 직후 멈춘 프로세스(멀티 프로세스 재생의 클라이언트)는 프레임 표시가 둘이 안 돼 저장하지 못했다
        _profiler.getTimeline().recordFrameBegin( static_cast<uint64>( MonotonicClock::now().count() ) );
        const DevCommandResult saved = ProfilerTraceFile::saveRecentFrames( _profiler, ProfilerTimeline::kFrameCapacity - 1, path, ProfilerTraceMeta::makeCurrent( ProfilerTraceFile::getProcessName() ) );
        if ( saved.has_value() )
            SW_LOG_INFO_ID( "TraceRecorder.ExitTraceSaved", "Exit trace %#", *saved );
        else
            SW_LOG_WARNING_ID( "TraceRecorder.ExitTraceNotSaved", "Exit trace not saved to %#: %#", path.str(), saved.error()._reason );
    }
} // namespace sw
