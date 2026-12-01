#include "pch.h"

#include "Editor/Panels/Profiler/ProfilerPanel.h"

#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Foundation/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"

#include "DevTools/Profiling/Tracy/TracyProfilerBackend.h"
#include "DevTools/RenderDoc/RenderDocCapture.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/Panel/EditorPanelRegistrySubsystem.h"
#include "Editor/Common/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Input/EditorInputGUI.h"
#include "Editor/Common/Widgets/EditorTimeline.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Profiling/ProfilerBackend.h"
#include "Engine/Reflection/EnumNameCache.h"

#include <imgui.h>
#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct ProfilerPanelInternal
        {
            static constexpr Color kTimelineLabel{ Color::fromBytes( 0, 0, 0, 255 ) };
            static constexpr Color kFrameBoundary{ Color::fromBytes( 255, 255, 255, 160 ) };

            static constexpr Color kFrameOffsetText{ 1.0f, 0.8f, 0.25f, 1.0f };
            static constexpr Color kCallThreadText{ 0.6f, 0.8f, 1.0f, 1.0f };
            template <uint32 N>
            static void formatBytes( uint64 bytes, fixed_string<N>& out )
            {
                if ( bytes < constant::memory::kBytesPerKilobyte )
                    formatstring( out.data(), out.capacity(), "%# B", bytes );

                else if ( bytes < constant::memory::kBytesPerMegabyte )
                    formatstring( out.data(), out.capacity(), "%# KB", Fmt( static_cast<float64>( bytes ) / constant::memory::kBytesPerKilobyte, Format().precision( 2 ) ) );
                else if ( bytes < constant::memory::kBytesPerGigabyte )
                    formatstring( out.data(), out.capacity(), "%# MB", Fmt( static_cast<float64>( bytes ) / constant::memory::kBytesPerMegabyte, Format().precision( 2 ) ) );
                else
                    formatstring( out.data(), out.capacity(), "%# GB", Fmt( static_cast<float64>( bytes ) / ( constant::memory::kBytesPerGigabyte ), Format().precision( 2 ) ) );
            }

            /** @brief 아는 값은 `formatBytes` 로, 드라이버가 응답하지 않은 값은 "Unknown" 으로 표시합니다. */
            template <uint32 N>
            static void formatKnownBytes( uint64 bytes, bool bKnown, fixed_string<N>& out )
            {
                if ( bKnown == false )
                {
                    formatstring( out.data(), out.capacity(), "Unknown" );
                    return;
                }
                formatBytes( bytes, out );
            }

            /** @brief 스레드 이름 영역의 폭입니다. UI 단위이며 DPI 배율을 곱합니다. */
            static constexpr float32 kTimelineLabelColumns = 17.0f;
            /** @brief 겹 하나의 높이에서 글자 줄 위에 더하는 여백입니다. UI 단위이며 DPI 배율을 곱합니다. */
            static constexpr EditorPx kTimelineLanePadding{ 4.0f };
            /** @brief 구간 이름을 사각형 안쪽으로 들이는 폭입니다. UI 단위이며 DPI 배율을 곱합니다. */
            static constexpr EditorPx kTimelineLabelInset{ 2.0f };

            /** @brief 슬롯마다 다른 색을 냅니다. 슬롯 번호로 색상환을 돌려 고릅니다. */
            static ImU32 computeSlotColor( uint32 slot )
            {
                constexpr uint32 kHueStepDegrees = 47;
                constexpr uint32 kDegreesPerTurn = 360;
                const float32    hue             = static_cast<float32>( ( slot * kHueStepDegrees ) % kDegreesPerTurn ) / static_cast<float32>( kDegreesPerTurn );
                return ImGui::GetColorU32( EditorColorUtil::toImVec4( Color::fromHueSaturationValue( hue, 0.55f, 0.85f ) ) );
            }

#if !defined( SW_SHIPPING )
            /**
             * @brief 프레임 단계 — 멀티 프로세스 재생이 Stop 뒤에 합친 트레이스를 Profiler 창 Timeline 탭에 한 번 엽니다.
             * @details 멈추는 길(툴바 · Session 탭 · `netplay.stop`)이 셋이고 툴바(GUI 층)는 이 창(Panels 층)을 include 하지 못하므로, 창이 닫혀 있어도 도는 단계에서 묻는다.
             */
            static void openMergedNetPlayTrace()
            {
                const AbsolutePath mergedTracePath = ProfilerViewModel::takeMergedNetPlayTrace();
                if ( mergedTracePath.empty() == false )
                    (void)ProfilerPanel::openTraceInTimeline( EditorPanelRegistrySubsystem::getInEditorScope(), mergedTracePath ); // 실패 이유는 그 함수가 로그에 남긴다
            }
#endif

            /** @brief 태그별 메모리 통계 표입니다. */
            static void drawMemoryTagTable( MemoryProfiler& profiler )
            {
                const EditorTableScope table = EditorWidgets::beginHeaderTable( "MemoryStatsTable", { { "Tag" }, { "Current Bytes" }, { "Share" }, { "Current Count" }, { "Total Allocated" } },
                                                                                ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable );
                if ( table.isOpen() == false )
                    return;

                fixed_string<constant::buffer::kMax32> arrBytesBuffer;
                fixed_string<constant::buffer::kMax32> arrTotalBuffer;

                // 현재 살아 있는 바이트가 큰 태그부터 표시한다. 한 번도 할당하지 않은 태그는 행을 만들지 않는다. Unknown 은 항상 만든다. 태그가 지정되지 않은 진입점의 할당량이기 때문이다.
                const uint64 liveBytes = profiler.getLiveAllocatedBytes();
                for ( const MemoryTag tag : profiler.makeTagOrderByLiveBytes() )
                {
                    const auto& stats = profiler.getStats( tag );
                    if ( tag != MemoryTag::Unknown && stats._totalAllocatedBytes == 0 )
                        continue;

                    const uint64 currentBytes = stats._currentAllocatedBytes;
                    formatBytes( currentBytes, arrBytesBuffer );
                    formatBytes( stats._totalAllocatedBytes, arrTotalBuffer );

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text( "%s", MemoryProfiler::getMemoryTagName( tag ) );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%s", arrBytesBuffer.c_str() );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%.1f%%", liveBytes == 0 ? 0.0 : static_cast<float64>( currentBytes ) * constant::ratio::kPercent<float64> / static_cast<float64>( liveBytes ) );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%u", static_cast<uint32>( stats._currentAllocationCount ) );
                    ImGui::TableNextColumn();

                    ImGui::Text( "%s", arrTotalBuffer.c_str() );
                }
            }

            /**
             * @brief 누수 측정 창(`MemoryLeakWindow`)을 열고 닫아 `FullStacks` 보고서를 보입니다.
             * @details 기동 뒤 기준선 창은 보통 열려 있어(`TagTotals`) 두 번째 창을 열 수 없다. 그래서 단추 하나가 "열려 있으면 닫아 보고서를 받고, 곧바로 `FullStacks` 로 다시 연다"를
             *          한다 — 종료 보고(`DiagnosticsSubsystem`)가 늘 열린 창을 닫으므로 창이 없는 채로 남지 않는다. `FullStacks` 는 할당마다 스택을 잡아 느려진다(켠 뒤부터 새로 태어난 블록만 잰다).
             */
            static void drawLeakWindow( MemoryLeakWindow& leakWindow, LeakWindowReport& inoutReport )
            {
                const bool bOpen = leakWindow.isOpen();
                ImGui::TextUnformatted( bOpen ? "Leak window: open" : "Leak window: closed" );
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonShape::Text, bOpen ? "Report And Restart As FullStacks" : "Open FullStacks Window" } ) )
                {
                    if ( bOpen )
                        inoutReport = leakWindow.close();
                    leakWindow.open( LeakWindowDetail::FullStacks );
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "FullStacksRecordsTheCallStackOfEvery" ) );
                if ( inoutReport._bValid == false )
                {
                    ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoLeakReportYet" ) );
                    return;
                }

                fixed_string<constant::buffer::kMax128> summary;
                formatstring( summary.data(), summary.capacity(), "%# B in %# blocks, %# rounds (%# blocks from other threads)", inoutReport._totalBytes, inoutReport._totalBlockCount,
                              inoutReport._roundCount, inoutReport._foreignThreadBlockCount );
                ImGui::TextUnformatted( summary.c_str() );
                const EditorTableScope table = EditorWidgets::beginHeaderTable( "LeakWindowTable", { { "Bytes (Blocks)" }, { "Round" }, { "Tag" }, { "First Frame" } },
                                                                                ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable );
                if ( table.isOpen() == false )
                    return;
                uint32 displayCount = 0;
                for ( const LeakWindowEntry& entry : inoutReport._listEntry )
                {
                    if ( displayCount++ >= LeakWindowReport::kDefaultMaxPrintedEntry )
                        break;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    fixed_string<constant::buffer::kMax64> sizeBuffer;
                    formatstring( sizeBuffer.data(), sizeBuffer.capacity(), "%# B (%# blocks)", entry._bytes, entry._blockCount );
                    ImGui::TextUnformatted( sizeBuffer.c_str() );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%u", static_cast<uint32>( entry._bornRound ) );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( MemoryProfiler::getMemoryTagName( entry._tag ) );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( entry._firstFrame.empty() ? "(TagTotals window: no stack)" : entry._firstFrame.c_str() );
                }
            }

            /** @brief 살아 있는 할당이 큰 호출 스택 표입니다(최대 100 개). */
            static void drawTopCallStacks( MemoryProfiler& profiler )
            {
                vector<CallStackAllocInfo> listTopStack = profiler.getTopCallStacks();

                if ( listTopStack.empty() )
                {
                    ImGui::TextUnformatted( SW_LOCKEY( "EdText", "NoDetailedCallStackDataAvailableOrAll" ) );
                    return;
                }
                const EditorTableScope table = EditorWidgets::beginHeaderTable( "CallStackTable", { { "Bytes (Count)" }, { "Call Stack" } }, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable );
                if ( table.isOpen() == false )
                    return;

                int32 displayCount{ 0 };
                for ( const auto& info : listTopStack )
                {
                    if ( displayCount++ > 100 )
                        break; // 최대 100개만 표시한다

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    fixed_string<constant::buffer::kMax64> allocBuffer;
                    formatstring( allocBuffer.data(), allocBuffer.capacity(), "%# B (%# allocs)", info._currentBytes, info._currentCount );
                    ImGui::TextUnformatted( allocBuffer.c_str() );

                    ImGui::TableNextColumn();

                    // 호출 스택을 펼쳐 볼 수 있도록 트리로 만든다
                    StringBuilder<constant::buffer::kMax256> treeLabelBuilder;
                    treeLabelBuilder.appendFormat( "Stack Hash: %#", info._stack._hash );
                    string treeLabel{ treeLabelBuilder.view() };
                    if ( const EditorTreeNodeScope node = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Node, treeLabel.c_str() } ) )
                    {
                        string stackString = CallStackCapture::symbolize( info._stack );
                        ImGui::TextUnformatted( stackString.c_str() );
                    }
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    SW_EDITOR_PANEL( ProfilerPanel, ProfilerPanel::kPanelID, EditorPanelCategory::Core, 500 );
#if !defined( SW_SHIPPING )
    // 패널보다 앞 — 이번 프레임에 연 창이 그대로 그려진다(`EditorFrameStepOrder::kCommands` 와 같은 위치).
    SW_EDITOR_FRAME_STEP( ProfilerOpenMergedNetPlayTrace, "profiler.openMergedNetPlayTrace", EditorFrameStepOrder::kCommands + 10,
                          &ProfilerPanelInternal::openMergedNetPlayTrace );
#endif

    ProfilerPanel::ProfilerPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _capture{}
        , _timeline{}
        , _timelineState{}
        , _performance{}
        , _viewModel{}
        , _sceneState{}
        , _listScratchRow{}
        , _listScratchSeries{}
        , _arrFilter{}
        , _leakReport{}
    {
    }

    void ProfilerPanel::drawContent()
    {
        _capture.update( ProfilerViewModel::getFrameProfiler() );

        if ( const EditorTabScope tabBar = EditorWidgets::beginTabBar( "ProfilerTabs" ) )
        {
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "CPUScopes" ) ) )
            {
                drawScopeTab( ProfilerScopeKind::CPU );
            }
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "GPUPasses" ) ) )
            {
                drawScopeTab( ProfilerScopeKind::GPU );
            }
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Counters" ) ) )
            {
                drawScopeTab( ProfilerScopeKind::Counter );
            }
#if !defined( SW_SHIPPING )
            const ImGuiTabItemFlags timelineFlags = _timeline.consumeTimelineTabRequest() ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
#else
            constexpr ImGuiTabItemFlags timelineFlags = ImGuiTabItemFlags_None;
#endif
            {
                const EditorTabScope timelineTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Timeline" ), timelineFlags );
                EditorAutomationMarks::record( "profiler.timeline.tab" );
                if ( timelineTab )
                    drawTimelineTab();
            }
            {
                const EditorTabScope callTreeTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "CallTree" ) );
                EditorAutomationMarks::record( "profiler.callTree.tab" );
                if ( callTreeTab )
                    drawCallTreeTab();
            }
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "PerformanceScene" ) ) )
            {
                drawPerformanceTab();
            }
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Memory" ) ) )
            {
                drawMemoryTab();
            }
            if ( const EditorTabScope tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "GPUMemory" ) ) )
            {
                drawGPUMemoryTab();
            }
        }
    }

    void ProfilerPanel::drawScopeTab( ProfilerScopeKind kind )
    {
        drawCaptureControls();
        drawFrameGraph();
        ImGui::Separator();
        drawScopeTable( kind );
    }

    void ProfilerPanel::drawCaptureControls()
    {
        drawCaptureHistoryControls();
        drawExternalProfilerControls();
    }

    void ProfilerPanel::drawCaptureHistoryControls()
    {
        bool bCollect = _capture.isCollecting();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Collect" ), &bCollect } ) )
            _capture.setCollect( ProfilerViewModel::getFrameProfiler(), bCollect );
        // 창 크기 · 모은 프레임 수는 도구줄에 늘 펼치지 않고 Collect 툴팁에 둔다 — 도구줄이 두 줄로 넘쳤다(유니티 Profiler 도 프레임 수는 호버로 본다).
        const ProfilerScopeHistory& history        = _capture.getHistory();
        const uint64                capturedFrames = MathUtil::min( history.getCapturedFrameCount(), static_cast<uint64>( UINT32_MAX ) );
        EditorWidgets::drawTooltip( SW_LOCKEYFORMAT( "EdFormat", "FramesWindowCaptured", TextArgumentList().addInteger( "windowFrame", static_cast<int64>( history.getWindowFrame() ) ).addInteger( "capturedFrames", static_cast<int64>( capturedFrames ) ) ).c_str() );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Clear" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Clear" ) } ) )
            _capture.clear();
        EditorAutomationMarks::record( "profiler.capture.clear" );

        // 정지, 스파이크, 캡처 파일을 다룬다. 유니티 Profiler 의 Record 끄기, 언리얼의 stat hitches, Save/Load 에 해당한다.
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( _capture.isPaused() ? "Resume" : "Pause" ) );
        if ( _capture.isPaused() )
        {
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Resume" ) } ) )
                _capture.resume();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "ResumeCapture" ) );
        }
        else if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Pause" ) } ) )
            _capture.pause();
        EditorAutomationMarks::record( "profiler.capture.pause" );
        EditorChrome::sameLineIfFits( ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize( "Pause on spike" ).x );
        bool bPauseOnSpike = _capture.isPauseOnSpike();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "PauseOnSpike" ), &bPauseOnSpike } ) )
            _capture.setPauseOnSpike( bPauseOnSpike );
        EditorAutomationMarks::record( "profiler.capture.pauseOnSpike" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "PauseOnSpike" ) );
        EditorChrome::sameLineIfFits( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldNumberEm" ) );
        EditorWidth::measured( ImGui::GetFontSize() * SW_THEME_METRIC( "Layout", "FieldNumberEm" ) ).applyToNextItem();
        EditorWidgets::dragFloat( SW_WIDGET_ID( "##spikeMs" ), &_capture.editSpikeThresholdMs(), 0.1f, 0.1f, 1000.0f, "%.1f ms" );
        EditorAutomationMarks::record( "profiler.capture.spikeMs" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "SpikeThreshold" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Save" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Save" ) } ) )
            (void)_capture.saveCapture(); // 결과는 모델이 로그에 남긴다
        EditorAutomationMarks::record( "profiler.capture.save" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "SaveCapture" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdVerb", "Load" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdVerb", "Load" ) } ) )
            (void)_capture.loadCapture(); // 결과는 모델이 로그에 남긴다
        EditorAutomationMarks::record( "profiler.capture.load" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "LoadCapture" ) );
    }

    void ProfilerPanel::drawExternalProfilerControls()
    {
        // Tracy. 시간축 분석은 외부 뷰어가 한다. 상태 한 줄과 여는 버튼을 둔다.
        EditorWidgets::drawToolbarSeparator();
        const IProfilerBackend* pBackend = ProfilerBackend::getActiveBackend();
        if ( TracyProfilerBackend::isCompiled() == false )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "TracyNotInThisBuild" ) );
        else if ( pBackend == nullptr )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "TracyOff" ) );
        else
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "TracyOnPortViewer", TextArgumentList().addInteger( "tracyPort", static_cast<int64>( TracyProfilerBackend::getDataPort() ) ).addText( "viewerConnected", pBackend->isViewerConnected() ? "connected" : "waiting" ) ).c_str() );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "OpenTracy" ) ) );
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( TracyProfilerBackend::isCompiled() == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "OpenTracy" ) } ) )
            {
                _viewModel.openTracyViewer();
            }
        }
        if ( _viewModel.getTracyError().empty() == false )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", _viewModel.getTracyError().c_str() );

        // RenderDoc 으로 GPU 프레임을 캡처한다(네 백엔드 모두). 붙어 있지 않으면 버튼이 회색이고 이유를 툴팁으로 보여 준다.
        EditorWidgets::drawToolbarSeparator();
        const bool bRenderDoc = RenderDocCapture::isAvailable();
        {
            const EditorChromeScope disabledScope = EditorChrome::beginDisabled( bRenderDoc == false );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "RenderDocCapture" ) } ) )
                RenderDocCapture::triggerCapture();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "RenderDocCapture" ) );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "OpenUI" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "OpenUI" ) } ) && RenderDocCapture::launchReplayUI() == false )
                SW_LOG_WARNING_ID( "ProfilerPanel.RenderDocReplayUICould", "RenderDoc replay UI could not be started" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "RenderDocOpenUI" ) );
        }
        if ( bRenderDoc == false )
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "RenderDocNotAttached" ) );
    }

    void ProfilerPanel::drawTimelineToolbar( FrameProfilerSubsystem& profiler, bool bRecording )
    {
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, bRecording ? "Stop Recording" : "Record" } ) )
            _timeline.toggleRecording( profiler, _capture, ProfilerRecordingView::Timeline );
        EditorAutomationMarks::record( "profiler.timeline.record" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "TimelineRecord" ) );

        ImGui::SameLine();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Frames" ) );
        for ( const uint32 frameChoice : ProfilerTimelineViewModel::kArrFrameChoice )
        {
            fixed_string<constant::buffer::kMax16> label;
            formatstring( label.data(), label.capacity(), "%#", frameChoice );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( label.c_str() ) );
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Radio, label.c_str(), nullptr, _timeline.getFrameCount() == frameChoice } ) )
                _timeline.setFrameCount( frameChoice );
        }
        bool bFrozen = _timeline.isTimelineFrozen();
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "Freeze" ) ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "Freeze" ), &bFrozen } ) )
            _timeline.setTimelineFrozen( bFrozen );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "Freeze" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Fit" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Fit" ) } ) )
            _timeline.fit();
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "Fit" ) );
#if !defined( SW_SHIPPING )
        EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "SaveTrace" ) ) );
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "SaveTrace" ) } ) )
            _timeline.saveTrace( profiler );
        EditorAutomationMarks::record( "profiler.timeline.saveTrace" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "SaveTrace" ) );
        ImGui::NewLine();
        drawTraceControls();
#endif
        ImGui::SameLine();
        ImGui::TextDisabled( "| wheel = zoom, drag = pan, deep analysis: Tracy" );
    }

    void ProfilerPanel::drawTimelineTab()
    {
        FrameProfilerSubsystem& profiler   = ProfilerViewModel::getFrameProfiler();
        ProfilerTimeline&       timeline   = profiler.getTimeline();
        const bool              bRecording = timeline.isRecording();
        drawTimelineToolbar( profiler, bRecording );

        _timeline.collect( timeline );
        const vector<ProfilerTimelineThread>& listDraw = _timeline.getDrawThreads();
        if ( listDraw.empty() )
        {
            ImGui::TextDisabled( "%s", bRecording ? "Waiting for frames..." : "Press Record to capture the last frames per thread, or Load Trace." );
            return;
        }
        drawTimelineCanvas( listDraw, _timeline.getLoadedSlotNames() );
    }

#if !defined( SW_SHIPPING )
    bool ProfilerPanel::openTraceInTimeline( EditorPanelRegistrySubsystem& panelManager, const AbsolutePath& path )
    {
        ProfilerPanel* pPanel = panelManager.findPanel<ProfilerPanel>();
        if ( pPanel == nullptr || panelManager.setPanelOpen<ProfilerPanel>( true ) == false )
        {
            SW_LOG_WARNING_ID( "ProfilerPanel.NoProfilerWindowOpen", "No Profiler window to open %# in", string( path.str() ) );
            return false;
        }
        if ( pPanel->_timeline.loadTraceFile( path ) == false )
            return false;
        pPanel->_timeline.requestTimelineTab();
        return true;
    }

    void ProfilerPanel::drawTraceControls()
    {
        if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "LoadTrace" ) } ) && _timeline.loadLatestTrace() == false )
            SW_LOG_WARNING_ID( "ProfilerPanel.TraceStatus", "%#", _timeline.getTraceStatus() );
        EditorAutomationMarks::record( "profiler.timeline.loadTrace" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "LoadTrace" ) );
        if ( _timeline.hasLoadedTrace() )
        {
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Unload" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Unload" ) } ) )
                _timeline.unloadTrace();
            EditorAutomationMarks::record( "profiler.timeline.unloadTrace" );
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "UnloadTrace" ) );
        }
        ImGui::SameLine();
        constexpr float32 kTraceSearchColumns = 20.0f; ///< 글자 칸 수
        EditorWidgets::drawSearchField( "##traceSearch", _timeline.editTraceSearch(), constant::buffer::kMax128, SW_LOCKEY( "EditorProfiler", "FindScopeHint" ), EditorWidth::columns( kTraceSearchColumns ), false, "profiler.timeline.traceSearch" );
        if ( _timeline.getTraceStatus().empty() == false )
            ImGui::TextDisabled( "%s", _timeline.getTraceStatus().c_str() );
    }

#endif

    namespace
    {
        /**
         * @brief Timeline 탭의 스레드 행입니다. 행 높이는 그 스레드의 겹 수이고, 구간 · 프레임 경계선은 행 그래프로 그린다(언리얼 Insights 타이밍 뷰의 스레드 트랙).
         * @details 프레임마다 구간 수천 개를 그린다. 배치(`ProfilerTimelineViewModel::layout`)가 보이는 구간만 같은 목록에 다시 채우고, 행은 그 목록에서 제 스레드 몫만 이분 탐색으로 찾아 그린다.
         */
        struct ProfilerThreadTracks final : IEditorTimelineTrackSource
        {
            const ProfilerTimelineViewModel&      _timeline;
            const vector<ProfilerTimelineThread>& _listThread;
            const vector<string>*                 _pLoadedSlotName;
            const FrameProfilerSubsystem*         _pProfiler;
            float32                               _laneLines;    ///< 겹 하나의 높이(글자 줄)
            const ProfilerTimelineRect*           _pHoveredRect; ///< 마우스 아래 구간(없으면 nullptr)
            uint32                                _searchMatched;

            ProfilerThreadTracks( const ProfilerTimelineViewModel& timeline, const vector<ProfilerTimelineThread>& listThread, const vector<string>* pLoadedSlotName, float32 laneLines )
                : _timeline{ timeline }
                , _listThread{ listThread }
                , _pLoadedSlotName{ pLoadedSlotName }
                , _pProfiler{ &ProfilerViewModel::getFrameProfiler() } // 필수 서비스: 없으면 버그
                , _laneLines{ laneLines }
                , _pHoveredRect{ nullptr }
                , _searchMatched{ 0 }
            {
            }

            int32   getRowCount() const override { return static_cast<int32>( _listThread.size() ); }
            float32 getRowHeightLines( int32 row ) const override { return static_cast<float32>( _timeline.getLaneCounts()[static_cast<size_t>( row )] ) * _laneLines; }
            void    drawRowLabel( int32 row, float32 /*width*/ ) override { ImGui::TextUnformatted( _listThread[static_cast<size_t>( row )]._name.c_str() ); }
            void    collectRow( int32 /*row*/, vector<EditorTimelineKey>& /*outListKey*/, vector<EditorTimelineSection>& /*outListSection*/ ) override {}
            void    onRowPressed( int32 /*row*/, const EditorTimelinePress& /*press*/ ) override {}

            void drawRowGraph( int32 row, const EditorTimelineRowArea& area ) override
            {
                const vector<ProfilerTimelineRect>& listRect   = _timeline.getRects();
                const uint32                        thread     = static_cast<uint32>( row );
                const float32                       laneHeight = ( area._bottom - area._top ) / static_cast<float32>( _timeline.getLaneCounts()[static_cast<size_t>( row )] );
                const float32                       inset      = ProfilerPanelInternal::kTimelineLabelInset.toScreen();
                const bool                          bHovered   = ImGui::IsItemHovered();
                const ImVec2                        mouse      = ImGui::GetMousePos();
                ImDrawList*                         pDrawList  = ImGui::GetWindowDrawList();
                // 배치는 스레드 순서로 채운다
                auto it = std::lower_bound( listRect.begin(), listRect.end(), thread, []( const ProfilerTimelineRect& rect, uint32 value )
                { return rect._threadIndex < value; } );
                for ( ; it != listRect.end() && it->_threadIndex == thread; ++it )
                {
                    const ProfilerTimelineRect&  rect  = *it;
                    const ProfilerTimelineEvent& event = _listThread[rect._threadIndex]._listEvent[rect._eventIndex];
                    const ImVec2                 minPoint{ area._left + rect._x0, area._top + static_cast<float32>( rect._depth ) * laneHeight };
                    const ImVec2                 maxPoint{ area._left + rect._x1, minPoint.y + laneHeight - 1.0f };
                    const utf8*                  pName     = ProfilerTimelineViewModel::findSlotName( _pProfiler, _pLoadedSlotName, event._slot );
                    ImU32                        slotColor = ProfilerPanelInternal::computeSlotColor( event._slot );
#if !defined( SW_SHIPPING )
                    // 검색어가 있으면 일치하는 구간만 또렷하게 두고 나머지는 흐리게 한다.
                    if ( _timeline.matchesTraceSearch( pName ) )
                        ++_searchMatched;
                    else
                        slotColor = ( slotColor & 0x00FFFFFFu ) | ( 50u << IM_COL32_A_SHIFT );
#endif
                    pDrawList->AddRectFilled( minPoint, maxPoint, slotColor );
                    if ( rect._bShowsLabel == SW_TRUE && pName != nullptr )
                    {
                        const ImVec4 clip( minPoint.x, minPoint.y, maxPoint.x, maxPoint.y );
                        pDrawList->AddText( nullptr, 0.0f, ImVec2{ minPoint.x + inset, minPoint.y + inset }, EditorColorUtil::toImU32( ProfilerPanelInternal::kTimelineLabel ), pName, nullptr, 0.0f, &clip );
                    }
                    if ( bHovered && minPoint.x <= mouse.x && mouse.x <= maxPoint.x && minPoint.y <= mouse.y && mouse.y <= maxPoint.y )
                        _pHoveredRect = &rect;
                }
                const ImU32 boundaryColor = EditorColorUtil::toImU32( ProfilerPanelInternal::kFrameBoundary );
                for ( const uint64 frameBegin : _timeline.getFrameBegins() )
                {
                    const float32 lineX = area._left + ProfilerTimelineLayout::computeX( frameBegin, _timeline.getViewBegin(), _timeline.getViewEnd(), area._right - area._left );
                    pDrawList->AddLine( ImVec2{ lineX, area._top }, ImVec2{ lineX, area._bottom }, boundaryColor, 1.0f );
                }
            }
        };
    } // namespace

    void ProfilerPanel::drawTimelineTooltip( const vector<ProfilerTimelineThread>& listThread, const ProfilerTimelineRect& hoveredRect, const vector<string>* pLoadedSlotName )
    {
        const FrameProfilerSubsystem* pProfiler = &ProfilerViewModel::getFrameProfiler(); // 필수 서비스: 없으면 버그
        const ProfilerTimelineEvent&  event     = listThread[hoveredRect._threadIndex]._listEvent[hoveredRect._eventIndex];
        const utf8*                   pName     = ProfilerTimelineViewModel::findSlotName( pProfiler, pLoadedSlotName, event._slot );
        const EditorPopupScope        tooltip   = EditorInputGUI::beginTooltip();
        if ( tooltip.isOpen() == false )
            return;
        ImGui::TextUnformatted( pName != nullptr ? pName : "?" );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Depth", TextArgumentList().addDecimal( "endNanos", static_cast<float64>( static_cast<float64>( event._endNanos - event._beginNanos ) / constant::time::kNanosecondsPerMicrosecond ), 1 ).addInteger( "depth", static_cast<int64>( event._depth ) ) ).c_str() );
        ImGui::TextDisabled( "%s", listThread[hoveredRect._threadIndex]._name.c_str() );
        // 같은 구간(같은 스레드, 같은 슬롯)의 횟수, 합계, 최대를 구한다. 어느 구간이 늘었는지 한눈에 볼 수 있다.
        uint32  sameCount{ 0 };
        float64 sameTotalUs{ 0.0 };
        float64 sameMaxUs{ 0.0 };
        for ( const ProfilerTimelineEvent& other : listThread[hoveredRect._threadIndex]._listEvent )
        {
            if ( other._slot != event._slot )
                continue;
            const float64 micros = static_cast<float64>( other._endNanos - other._beginNanos ) / constant::time::kNanosecondsPerMicrosecond;
            ++sameCount;
            sameTotalUs += micros;
            sameMaxUs = MathUtil::max( sameMaxUs, micros );
        }
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "SameScopeHereX", TextArgumentList().addInteger( "sameCount", static_cast<int64>( sameCount ) ).addDecimal( "sameTotalUs", static_cast<float64>( sameTotalUs ), 1 ).addDecimal( "sameMaxUs", static_cast<float64>( sameMaxUs ), 1 ) ).c_str() );
    }

    void ProfilerPanel::drawTimelineCanvas( const vector<ProfilerTimelineThread>& listThread, const vector<string>* pLoadedSlotName )
    {
        EditorTimeline timeline;
        timeline._pID            = "##profilerTimeline";
        timeline._drag           = EditorTimelineDrag::Pan;
        timeline._labelWidth     = EditorWidth::columns( ProfilerPanelInternal::kTimelineLabelColumns );
        timeline._width          = EditorWidth::fill();
        const float32 labelWidth = timeline._labelWidth.toImGui();
        const float32 totalWidth = MathUtil::max( ImGui::GetContentRegionAvail().x, labelWidth + 1.0f );
        // 위젯 단위는 보이는 범위 시작에서 잰 나노초다. 범위(uint64 나노초)는 모델이 들고, 위젯이 돌려준 확대 · 이동 요청을 픽셀로 바꿔 모델에 준다.
        const float64 span       = static_cast<float64>( _timeline.getViewEnd() - _timeline.getViewBegin() );
        const float32 trackWidth = totalWidth - labelWidth;
        timeline._viewEnd        = span;
        _timeline.layout( trackWidth );

        const float32              lineHeight = ImGui::GetTextLineHeight();
        ProfilerThreadTracks       tracks{ _timeline, listThread, pLoadedSlotName, ( lineHeight + ProfilerPanelInternal::kTimelineLanePadding.toScreen() ) / lineHeight };
        const EditorTimelineResult result = timeline.drawTracks( _timelineState, tracks );
#if !defined( SW_SHIPPING )
        _timeline.setTraceSearchMatchCount( tracks._searchMatched );
#endif
        if ( tracks._pHoveredRect != nullptr )
            drawTimelineTooltip( listThread, *tracks._pHoveredRect, pLoadedSlotName );
        if ( result._zoomFactor != 1.0f )
            _timeline.zoom( result._zoomAnchor * trackWidth, trackWidth, result._zoomFactor );
        if ( result._scrollDelta != 0.0 && span > 0.0 )
            _timeline.pan( static_cast<float32>( -result._scrollDelta / span * static_cast<float64>( trackWidth ) ), trackWidth );
    }
    void ProfilerPanel::drawFrameGraph()
    {
        // 게임 스레드, 렌더 스레드, GPU 세 줄을 그린다. 같은 축(ms)으로 그려야 어느 쪽이 프레임 시간을 정하는지 보인다.
        static constexpr const utf8* kArrSeriesName[] = { ProfileKey::kGameFrame.c_str(), ProfileKey::kRenderFrame.c_str(), ProfileKey::kGPUFrame.c_str() };
        float32                      maxMicro{ 1000.0f };
        for ( const utf8* pSeriesName : kArrSeriesName )
        {
            if ( _capture.getHistory().copySeries( pSeriesName, _listScratchSeries ) == false )
                continue;
            for ( const float32 value : _listScratchSeries )
            {
                maxMicro = MathUtil::max( maxMicro, value );
            }
        }
        const float32 maxMs = maxMicro / constant::time::kMicrosecondsPerMillisecond;
        for ( const utf8* pSeriesName : kArrSeriesName )
        {
            if ( _capture.getHistory().copySeries( pSeriesName, _listScratchSeries ) == false || _listScratchSeries.empty() )
            {
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "NoSamples", TextArgumentList().addText( "seriesName", pSeriesName ) ).c_str() );
                continue;
            }
            for ( float32& value : _listScratchSeries )
            {
                value /= 1000.0f;
            }
            fixed_string<constant::buffer::kMax64> overlay;
            formatstring( overlay.data(), overlay.capacity(), "%# %# ms", pSeriesName,
                          Fmt( static_cast<float64>( _listScratchSeries.back() ), Format().precision( 2 ) ) );
            // 이름은 그래프 안 머리글(overlay)에만 둔다 — ImGui 이름표를 주면 오른쪽에 같은 이름이 한 번 더 붙고 그래프가 창 폭의 2/3 에서 멈췄다.
            fixed_string<constant::buffer::kMax64> plotID{ "##" };
            plotID.append( pSeriesName );
            EditorWidth::fill().applyToNextItem();
            EditorWidgets::plotLines( plotID.c_str(), _listScratchSeries.data(), static_cast<int32>( _listScratchSeries.size() ), 0, overlay.c_str(), 0.0f,
                                      maxMs, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 2.5f ) ) ) );
            // 그래프의 한 프레임을 누르면 테이블의 "Last" 가 그 프레임 값이 된다. 유니티 Profiler 의 프레임 선택과 같다. 선택한 프레임에는 세로줄을 그린다.
            const ImVec2  plotMin    = ImGui::GetItemRectMin();
            const ImVec2  plotMax    = ImGui::GetItemRectMax();
            const float32 frameWidth = ( plotMax.x - plotMin.x ) / static_cast<float32>( _listScratchSeries.size() );
            if ( EditorInputGUI::wasItemClicked() && frameWidth > 0.0f )
            {
                const int32 clicked   = static_cast<int32>( ( EditorInputGUI::readPointer()._position._x - plotMin.x ) / frameWidth );
                const int32 lastIndex = static_cast<int32>( _listScratchSeries.size() ) - 1;
                _capture.selectFrameOffset( static_cast<uint32>( lastIndex - MathUtil::clamp( clicked, 0, lastIndex ) ) );
            }
            EditorAutomationMarks::recordFormat( "profiler.graph.%#", pSeriesName );
            const uint32 frameOffset = _capture.getSelectedFrameOffset();
            if ( frameOffset > 0 )
            {
                const float32 lineX = plotMax.x - ( static_cast<float32>( frameOffset ) + 0.5f ) * frameWidth;
                ImGui::GetWindowDrawList()->AddLine( ImVec2{ lineX, plotMin.y }, ImVec2{ lineX, plotMax.y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ) );
            }
        }
        if ( _capture.getSelectedFrameOffset() > 0 )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( ProfilerPanelInternal::kFrameOffsetText ), "%s", SW_LOCKEYFORMAT( "EdFormat", "LastColumnShowsThe", TextArgumentList().addInteger( "selectedFrameOffset", static_cast<int64>( _capture.getSelectedFrameOffset() ) ) ).c_str() );
            EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( SW_LOCKEY( "EdText", "Latest" ) ) );
            if ( EditorWidgets::drawButton( { EditorButtonShape::SmallText, SW_LOCKEY( "EdText", "Latest" ) } ) )
                _capture.selectFrameOffset( 0 );
        }
    }

    void ProfilerPanel::drawScopeTable( ProfilerScopeKind kind )
    {
        EditorWidgets::drawSearchField( "##profilerScopeFilter", _arrFilter, constant::buffer::kMax128, SW_LOCKEY( "EditorProfiler", "FilterScopesHint" ) );
        const bool            bCounter = kind == ProfilerScopeKind::Counter;
        const utf8* const     pUnit    = bCounter ? "" : " (us)";
        const ImGuiTableFlags flags    = ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                      ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
        // 열 id 는 정렬 열(`ProfilerSortColumn`)이다 — 정렬 명세가 열 번호 대신 이 id 를 돌려준다.
        fixed_string<constant::buffer::kMax32> lastHeader;
        fixed_string<constant::buffer::kMax32> averageHeader;
        fixed_string<constant::buffer::kMax32> p50Header;
        fixed_string<constant::buffer::kMax32> p99Header;
        fixed_string<constant::buffer::kMax32> maxHeader;
        formatstring( lastHeader.data(), lastHeader.capacity(), "Last%#", pUnit );
        formatstring( averageHeader.data(), averageHeader.capacity(), "Avg%#", pUnit );
        formatstring( p50Header.data(), p50Header.capacity(), "p50%#", pUnit );
        formatstring( p99Header.data(), p99Header.capacity(), "p99%#", pUnit );
        formatstring( maxHeader.data(), maxHeader.capacity(), "Max%#", pUnit );
        const EditorTableScope table = EditorWidgets::beginHeaderTable( "##profilerScopes",
                                                                        { EditorTableColumn::stretch( "Scope", 3.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::Name ) ),
                                                                          EditorTableColumn::stretch( lastHeader.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::Last ) ),
                                                                          EditorTableColumn::stretch( averageHeader.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::Average ) ),
                                                                          EditorTableColumn::stretch( p50Header.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::P50 ) ),
                                                                          EditorTableColumn::stretch( p99Header.c_str(), 1.0f, ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending ).withUserID( static_cast<uint32>( ProfilerSortColumn::P99 ) ),
                                                                          EditorTableColumn::stretch( maxHeader.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::Max ) ),
                                                                          EditorTableColumn::stretch( "Frames", 0.8f, ImGuiTableColumnFlags_NoSort ) },
                                                                        flags, EditorSize::fill() );
        if ( table.isOpen() == false )
            return;

        // 헤더를 누르면 정렬이 바뀐다. 집계 쪽의 정렬을 그대로 쓴다. ImGui 는 열 번호만 넘긴다.
        ImGuiTableSortSpecs* pSortSpecs = ImGui::TableGetSortSpecs();
        if ( pSortSpecs != nullptr && pSortSpecs->SpecsCount > 0 )
        {
            _capture.setSort( static_cast<ProfilerSortColumn>( pSortSpecs->Specs[0].ColumnUserID ),
                              pSortSpecs->Specs[0].SortDirection == ImGuiSortDirection_Descending ? SortOrder::Descending : SortOrder::Ascending );
        }

        _capture.makeRows( kind, _arrFilter, _listScratchRow );
        for ( const ProfilerScopeRow& row : _listScratchRow )
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted( row._name.c_str() );
            const float64 arrValue[] = { row._last, row._average, row._p50, row._p99, row._max };
            for ( const float64 value : arrValue )
            {
                ImGui::TableNextColumn();
                if ( value < 0.0 )
                    ImGui::TextDisabled( "-" );
                else if ( bCounter )
                    ImGui::Text( "%.0f", value );
                else
                    ImGui::Text( "%.1f", value );
            }
            ImGui::TableNextColumn();
            ImGui::Text( "%u", row._sampleCount );
        }
        if ( _listScratchRow.empty() )
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled( kind == ProfilerScopeKind::GPU ? "No GPU timestamps yet (this backend may not support them)" : "No samples yet" );
        }
    }

    void ProfilerPanel::drawPerformanceTab()
    {
        const ProfilerFrameTimeStats stats = _performance.sampleFrame();
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Current", TextArgumentList().addDecimal( "currentFPS", static_cast<float64>( stats._currentFPS ), 1 ).addDecimal( "currentMs", static_cast<float64>( stats._currentMs ), 2 ) ).c_str() );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "AverageAvgMinMax", TextArgumentList().addDecimal( "averageFPS", static_cast<float64>( stats._averageFPS ), 1 ).addDecimal( "averageMs", static_cast<float64>( stats._averageMs ), 2 ).addDecimal( "minMs", static_cast<float64>( stats._minMs ), 2 ).addDecimal( "maxMs", static_cast<float64>( stats._maxMs ), 2 ) ).c_str() );

        EditorWidth::fill().applyToNextItem();
        EditorWidgets::plotLines( "##frameTime", _performance.getHistory(), static_cast<int32>( ProfilerPerformanceViewModel::kHistoryCount ), static_cast<int32>( _performance.getHistoryOffset() ),
                                  "Frame Time (ms)", 0.0f, 33.3f, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, 4.0f ) ) ) );

        ImGui::Separator();

        drawSceneDistributionSection();

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "AssetKindSummary" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            _performance.pollCatalog();
            if ( EditorWidgets::drawButton( { EditorButtonShape::Text, SW_LOCKEY( "EdText", "ScanAssets" ) } ) )
                _performance.requestCatalogScan();

            for ( const EditorAssetKindCount& row : _performance.getKindCounts()._listKindCount )
            {
                ImGui::BulletText( "%s: %zu", row._pLabel, row._count );
            }
        }

        ImGui::Separator();

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "TaskManagerConcurrency" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "WorkerThreads", TextArgumentList().addInteger( "workerCount", static_cast<int64>( ProfilerViewModel::getWorkerCount() ) ) ).c_str() );
            ImGui::BulletText( "Task System: Active" );
        }
    }

    void ProfilerPanel::drawSceneDistributionSection()
    {
        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "ActiveSceneComponentDistribution" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            _viewModel.gatherScene( _sceneState ); // 접힌 섹션은 씬을 훑지 않는다 — 펼쳤을 때만 모은다
            const ProfilerSceneViewState& stats = _sceneState;
            if ( stats._bHasScene != SW_FALSE )
            {

                ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "TotalGameObjectsRoots", TextArgumentList().addInteger( "objectCount", static_cast<int64>( stats._objectCount ) ).addInteger( "rootCount", static_cast<int64>( stats._rootCount ) ) ).c_str() );
                ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "TotalAttachedComponents", TextArgumentList().addInteger( "componentCount", static_cast<int64>( stats._componentCount ) ) ).c_str() );

                if ( stats._listRow.empty() )
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorProfiler", "NoComponents" ) );
                else if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "CompDistributionTable", { { "Component Type" }, { "Active Instances" } }, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg ) )
                {
                    for ( const ProfilerComponentRow& row : stats._listRow )
                    {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted( row._typeName.c_str() );
                        ImGui::TableNextColumn();
                        ImGui::Text( "%u", row._instanceCount );
                    }
                }
            }
            else
            {
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoActiveScene" ) );
            }
        }

        ImGui::Separator();
    }

    void ProfilerPanel::drawGPUMemoryTab()
    {
        if ( ProfilerViewModel::gatherGPUMemory( _gpuMemoryState ) == false ) // 장치는 ViewModel 이 찾는다 — 이 창은 값만 본다
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorProfiler", "NoRHIDevice" ) );
            return;
        }
        const RHIMemorySummary& summary = _gpuMemoryState._summary;

        fixed_string<constant::buffer::kMax32> arrBytesBuffer;
        ProfilerPanelInternal::formatBytes( summary._trackedBytes, arrBytesBuffer );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Size", TextArgumentList().addText( "backendName", _gpuMemoryState._backendName.c_str() ).addText( "sizeBasis", getEnumName( summary._sizeBasis ) ) ).c_str() );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "TrackedOfUnknownSize", TextArgumentList().addText( "bytesBuf", arrBytesBuffer.c_str() ).addInteger( "unknownSizeCount", static_cast<int64>( summary._unknownSizeCount ) ) ).c_str() );

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "TrackedMemoryByKind" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            if ( const EditorTableScope table = EditorWidgets::beginHeaderTable( "GPUMemoryTable", { { "Kind" }, { "Live Bytes" }, { "Share" }, { "Count" }, { "Unknown Size" } },
                                                                                 ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable ) )
            {
                // 로그 보고와 같은 순서(바이트가 큰 항목부터)와 같은 이름을 쓴다. 크기 모름은 바이트 합에 넣지 않고 따로 센다.
                for ( const ProfilerGPUMemoryRow& row : _gpuMemoryState._listRow )
                {
                    const RHIMemoryKind       kind  = row._kind;
                    const RHIMemoryKindStats& stats = row._stats;
                    ProfilerPanelInternal::formatBytes( stats._liveBytes, arrBytesBuffer );
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( getEnumName( kind ) );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( arrBytesBuffer.c_str() );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%.1f%%", summary._trackedBytes == 0 ? 0.0
                                                                      : static_cast<float64>( stats._liveBytes ) * constant::ratio::kPercent<float64> / static_cast<float64>( summary._trackedBytes ) );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%u", stats._liveCount );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%u", stats._unknownSizeCount );
                }
            }
        }

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "Driver" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            // 드라이버가 응답하지 않은 항목은 "Unknown" 으로 표시하고, 0 으로 대체하지 않는다.
            const RHIMemoryBudget&                 budget = summary._budget;
            fixed_string<constant::buffer::kMax32> arrUsageBuffer;
            fixed_string<constant::buffer::kMax32> arrBudgetBuffer;
            fixed_string<constant::buffer::kMax32> arrAvailableBuffer;
            ProfilerPanelInternal::formatKnownBytes( budget._usageBytes, budget._bUsageKnown != SW_FALSE, arrUsageBuffer );
            ProfilerPanelInternal::formatKnownBytes( budget._budgetBytes, budget._bBudgetKnown != SW_FALSE, arrBudgetBuffer );
            ProfilerPanelInternal::formatKnownBytes( budget._availableBytes, budget._bAvailableKnown != SW_FALSE, arrAvailableBuffer );
            const utf8* pScope = budget._bUsageKnown == SW_FALSE          ? ""
                               : budget._scope == RHIMemoryScope::Process ? " (this process)"
                                                                          : " (whole device, other processes included)";
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Usage", TextArgumentList().addText( "usageBuf", arrUsageBuffer.c_str() ).addText( "scope", pScope ) ).c_str() );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Budget", TextArgumentList().addText( "budgetBuf", arrBudgetBuffer.c_str() ) ).c_str() );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Available", TextArgumentList().addText( "availableBuf", arrAvailableBuffer.c_str() ) ).c_str() );
            if ( summary._bOutsideKnown != SW_FALSE )
            {
                const bool bNegative = summary._outsideBytes < 0;
                ProfilerPanelInternal::formatBytes( static_cast<uint64>( bNegative ? -summary._outsideBytes : summary._outsideBytes ), arrBytesBuffer );
                ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "OutsideTrackerSwapChain", TextArgumentList().addText( "negative", bNegative ? "-" : "" ).addText( "bytesBuf", arrBytesBuffer.c_str() ) ).c_str() );
            }
            else
                ImGui::TextUnformatted( SW_LOCKEY( "EdText", "OutsideTrackerUnknownNoPerProcessDriverUsage" ) );
        }
    }

    void ProfilerPanel::drawMemoryTab()
    {
        // 없을 수 있다: Shipping 은 진단을 켠 때만 메모리 프로파일러를 만든다(DiagnosticsSubsystem) — 안내 문구가 맞다.
        MemoryProfiler* pProfiler = ProfilerViewModel::findMemoryProfiler();
        if ( pProfiler == nullptr )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorProfiler", "MemoryProfilerInactive" ) );
            return;
        }
        MemoryProfiler& profiler = *pProfiler;

        bool bTracking = profiler.isTrackingEnabled();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "EnableMemoryTracking" ), &bTracking } ) )
            profiler.setTrackingEnabled( bTracking );

        bool bDetailed = profiler.isDetailedTrackingEnabled();
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, SW_LOCKEY( "EdLabel", "EnableDetailedCallStackTrackingHighOverhead" ), &bDetailed } ) )
            profiler.setDetailedTrackingEnabled( bDetailed );

        ImGui::Separator();

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "GlobalStatisticsByTag" ), EditorTreeNodeFlags::DefaultOpen } ) )
            ProfilerPanelInternal::drawMemoryTagTable( profiler );

        ImGui::Separator();

        if ( bDetailed == false )
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "DetailedCallStackTrackingIsDisabled" ) );
        else if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "TopMemoryAllocationsByCallStack" ), EditorTreeNodeFlags::DefaultOpen } ) )
            ProfilerPanelInternal::drawTopCallStacks( profiler );

        ImGui::Separator();

        if ( const EditorTreeNodeScope section = EditorWidgets::drawTreeNode( { EditorTreeNodeShape::Header, SW_LOCKEY( "EdSection", "LeakWindowBlocksBornInTheWindow" ) } ) )
            ProfilerPanelInternal::drawLeakWindow( profiler.getLeakWindow(), _leakReport );
    }
    void ProfilerPanel::drawCallTreeTab()
    {
        FrameProfilerSubsystem& profiler   = ProfilerViewModel::getFrameProfiler();
        ProfilerTimeline&       timeline   = profiler.getTimeline();
        const bool              bRecording = timeline.isRecording();
        if ( EditorWidgets::drawButton( { EditorButtonShape::Text, bRecording ? "Stop Recording" : "Record" } ) )
            _timeline.toggleRecording( profiler, _capture, ProfilerRecordingView::CallTree );
        EditorAutomationMarks::record( "profiler.callTree.record" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "CallTreeRecord" ) );
        ImGui::SameLine();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Frames" ) );
        for ( const uint32 frameChoice : ProfilerTimelineViewModel::kArrFrameChoice )
        {
            ImGui::SameLine();
            fixed_string<constant::buffer::kMax16> label;
            formatstring( label.data(), label.capacity(), "%#", frameChoice );
            const EditorIDScope idScope( "callTreeFrames" );
            if ( EditorWidgets::drawToggle( { EditorToggleShape::Radio, label.c_str(), nullptr, _timeline.getFrameCount() == frameChoice } ) )
                _timeline.setFrameCount( frameChoice );
        }
        bool bFrozen = _timeline.isCallTreeFrozen();
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( "Freeze##callTree" ) );
        if ( EditorWidgets::drawToggle( { EditorToggleShape::Checkbox, EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Freeze" ), "Freeze##callTree" ), &bFrozen } ) )
            _timeline.setCallTreeFrozen( bFrozen );

        _timeline.updateCallTree( timeline, MonotonicClock::now() );
        const ProfilerCallTreeWindow& callTree = _timeline.getCallTree();
        if ( callTree.getRoots().empty() )
        {
            ImGui::TextDisabled( "%s", bRecording ? "Waiting for frames..." : "Press Record to fold the last frames into a call tree." );
            return;
        }

        const ImGuiTableFlags  flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
        const EditorTableScope table = EditorWidgets::beginHeaderTable( "##profilerCallTree",
                                                                        { EditorTableColumn::stretch( "Scope", 4.0f ),
                                                                          EditorTableColumn::stretch( "Total (ms)", 1.0f ),
                                                                          EditorTableColumn::stretch( "Self (ms)", 1.0f ),
                                                                          EditorTableColumn::stretch( "Calls", 0.8f ) },
                                                                        flags,
                                                                        EditorSize::fill() );
        if ( table.isOpen() == false )
            return;
        const vector<ProfilerCallNode>& listNode       = callTree.getNodes();
        const vector<string>&           listThreadName = callTree.getThreadNames();
        uint32                          shownThread    = ProfilerCallNode::kNoParent;
        for ( const uint32 root : callTree.getRoots() )
        {
            const uint32 threadIndex = listNode[root]._threadIndex;
            if ( threadIndex != shownThread && threadIndex < listThreadName.size() )
            {
                shownThread = threadIndex;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextColored( EditorColorUtil::toImVec4( ProfilerPanelInternal::kCallThreadText ), "%s", listThreadName[threadIndex].c_str() );
            }
            drawCallTreeNode( root );
        }
    }

    void ProfilerPanel::drawCallTreeNode( uint32 nodeIndex )
    {
        const FrameProfilerSubsystem*   pProfiler = &ProfilerViewModel::getFrameProfiler(); // 필수 서비스: 없으면 버그
        const ProfilerCallTreeWindow&   callTree  = _timeline.getCallTree();
        const vector<ProfilerCallNode>& listNode  = callTree.getNodes();
        const ProfilerCallNode&         node      = listNode[nodeIndex];
        if ( node._callCount == 0 ) // 창을 벗어난 프레임에서만 불린 경로 — 노드는 남지만 보이지 않는다
            return;
        const utf8* pName = pProfiler->findScopeName( node._slot );
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const EditorIDScope idScope( static_cast<int32>( nodeIndex ) );
        {
            const bool          bLeaf     = node._firstChild == ProfilerCallNode::kNoParent;
            EditorTreeNodeFlags treeFlags = EditorTreeNodeFlags::SpanFullWidth;
            // 바깥쪽 두 단계는 펼쳐 둔다. 프레임과 큰 단계가 바로 보이게 하기 위해서다.
            if ( node._depth < 2 )
                treeFlags |= EditorTreeNodeFlags::DefaultOpen;
            EditorTreeNodeDesc treeDesc{ EditorTreeNodeShape::Node, pName != nullptr ? pName : "?", treeFlags };
            treeDesc._bLeaf                      = bLeaf;
            const EditorTreeNodeScope treeNode   = EditorWidgets::drawTreeNode( treeDesc );
            const float64             frameCount = static_cast<float64>( MathUtil::max( callTree.getFrameCount(), 1u ) ); // 채워지는 동안은 창 크기보다 적다
            ImGui::TableNextColumn();
            ImGui::Text( "%.3f", static_cast<float64>( node._totalNanos ) / constant::time::kNanosecondsPerMillisecond / frameCount );
            ImGui::TableNextColumn();
            ImGui::Text( "%.3f", static_cast<float64>( node._selfNanos ) / constant::time::kNanosecondsPerMillisecond / frameCount );
            ImGui::TableNextColumn();
            ImGui::Text( "%u", node._callCount );
            if ( treeNode.isOpen() && bLeaf == false )
            {
                for ( uint32 child = node._firstChild; child != ProfilerCallNode::kNoParent; child = listNode[child]._nextSibling )
                {
                    drawCallTreeNode( child );
                }
            }
        }
    }
} // namespace sw::editor
