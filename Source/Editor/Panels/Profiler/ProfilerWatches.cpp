/**
 * @file ProfilerWatches.cpp
 * @brief 프로파일러 패널의 자동화 감시 값입니다 — `Editor.Profiler*`.
 * @details 감시 값 레지스트리(`Engine/Automation/Watch`)가 기능 층보다 아래라 기능이 자기 감시 값을 등록합니다. 등록은 이 .cpp 의 정적 등록자가 합니다. 패널 값은 창이 열려 있을 때만 냅니다.
 */
#include "pch.h"

#include "Editor/Common/GUI/Panel/EditorPanelWatch.h"
#include "Editor/Panels/Profiler/Model/ProfilerCaptureViewModel.h"
#include "Editor/Panels/Profiler/ProfilerPanel.h"

#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 트레이스 값(`which` 0 스레드 수, 1 검색 일치 수)입니다. 배포 구성에는 트레이스가 없어 0 입니다. */
        [[nodiscard]] bool tryGetProfilerTraceValue( uint32 which, float64& outValue )
        {
            const ProfilerPanel* pPanel = EditorPanelWatch::findPanel<ProfilerPanel>();
            if ( pPanel == nullptr )
                return false;
#if !defined( SW_SHIPPING )
            outValue = static_cast<float64>( which == 0 ? pPanel->getLoadedTraceThreadCount() : pPanel->getTraceSearchMatchCount() );
#else
            (void)which;
            outValue = 0.0;
#endif
            return true;
        }

        [[nodiscard]] bool tryGetProfilerLoadedTraceThreads( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetProfilerTraceValue( 0, outValue );
        }

        [[nodiscard]] bool tryGetProfilerTraceSearchMatches( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            return tryGetProfilerTraceValue( 1, outValue );
        }

        /** @brief 프로파일러 타임라인이 최근 4프레임에 이벤트를 남긴 스레드 수입니다. 녹화를 켜지 않았으면 0 입니다. */
        [[nodiscard]] bool tryGetProfilerTimelineThreadCount( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            constexpr uint32              kRecentFrameCount = 4;
            const FrameProfilerSubsystem* pProfiler         = ProfilerCaptureViewModel::findProfiler();
            if ( pProfiler == nullptr ) // 필수 서비스: 없으면 버그
            {
                SW_LOG_ERROR_ID( "ProfilerWatches.WatchProfilerTimelineThreadCountFrameProfilerMissing", "[Scenario] watch ProfilerTimelineThreadCount: FrameProfilerSubsystem is missing" );
                return false;
            }
            outValue = static_cast<float64>( pProfiler->getTimeline().countActiveThreads( kRecentFrameCount ) );
            return true;
        }
    } // namespace

    SW_AUTOMATION_PANEL_WATCH( editorProfilerCallTreeNodes, "Editor.ProfilerCallTreeNodes", "Nodes of the profiler call tree drawn last", ProfilerPanel, &ProfilerPanel::getCallTreeNodeCount, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorProfilerSelectedFrame, "Editor.ProfilerSelectedFrame", "Frame the profiler table shows: 0 latest, n frames ago",
                               ProfilerPanel, &ProfilerPanel::getSelectedFrameOffset, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorProfilerCapturePaused, "Editor.ProfilerCapturePaused", "1 while the profiler panel does not capture (spike, opened capture, Pause)",
                               ProfilerPanel, &ProfilerPanel::isCapturePaused, Simulation );
    SW_AUTOMATION_PANEL_WATCH( editorProfilerCapturedFrames, "Editor.ProfilerCapturedFrames", "Frames the profiler panel captured (or the opened capture holds)",
                               ProfilerPanel, &ProfilerPanel::getCapturedFrameCount, Simulation );
    SW_AUTOMATION_WATCH( editorProfilerLoadedTraceThreads, "Editor.ProfilerLoadedTraceThreads", "Threads of the trace file loaded into the profiler Timeline tab (0 when none)",
                         &tryGetProfilerLoadedTraceThreads, Simulation );
    SW_AUTOMATION_WATCH( editorProfilerTraceSearchMatches, "Editor.ProfilerTraceSearchMatches",
                         "Timeline events whose scope name matches the search text, counted over the last drawn timeline (all events when the text is empty)",
                         &tryGetProfilerTraceSearchMatches, Simulation );
    SW_AUTOMATION_WATCH( editorProfilerTimelineThreadCount, "Editor.ProfilerTimelineThreadCount",
                         "Threads with profile scopes in the profiler timeline over the last 4 frames (0 while not recording)",
                         &tryGetProfilerTimelineThreadCount, Simulation );
} // namespace sw::editor
