#include "pch.h"

#include "Editor/Panels/Diagnostics/Profiler/ProfilerPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Profiling/Tracy/TracyProfilerBackend.h"
#include "Dev/Tools/RenderDoc/RenderDocCapture.h"

#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widgets/EditorTimeline.h"
#include "Editor/Shell/Widgets/EditorVirtualList.h"
#include "Editor/Shell/Widgets/EditorWidgets.h"

#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>
#include <algorithm>

namespace sw::editor
{
    namespace
    {
        struct ProfilerPanelInternal
        {
            static constexpr float32 kMinSpikeMs                = 0.1f; ///< 스파이크 문턱 칸의 범위(ms)
            static constexpr float32 kMaxSpikeMs                = 1000.0f;
            static constexpr float32 kScopePlotLines            = 2.5f; ///< 글자 줄 수
            static constexpr float32 kFrameGraphLines           = 4.0f;
            static constexpr float32 kScopeColumnWeight         = 3.0f;
            static constexpr float32 kFramesColumnWeight        = 0.8f;
            static constexpr float32 kCallTreeScopeColumnWeight = 4.0f;
            static constexpr float32 kCallsColumnWeight         = 0.8f;
            static constexpr float32 kScopeColorSaturation      = 0.55f;
            static constexpr float32 kScopeColorValue           = 0.85f;
            static constexpr uint32  kColorChannelMask          = 0x00FFFFFFu;
            static constexpr uint32  kBackgroundSlotAlpha       = 50u;
            static constexpr float32 kFrameGraphMaxMilliseconds = 33.3f; ///< 프레임 시간 그래프의 위 끝(30 fps)

            /** @brief 아는 값은 `StringUtil::formatByteSize` 로, 드라이버가 응답하지 않은 값은 "Unknown" 으로 표시합니다. */
            static string formatKnownBytes( uint64 bytes, bool bKnown )
            {
                return bKnown ? StringUtil::formatByteSize( bytes ) : string{ "Unknown" };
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
                return ImGui::GetColorU32( EditorColorUtil::toImVec4( Color::fromHueSaturationValue( hue, kScopeColorSaturation, kScopeColorValue ) ) );
            }

            /**
             * @brief 프레임 단계 — 멀티 프로세스 재생이 Stop 뒤에 합친 트레이스를 Profiler 창 Timeline 탭에 한 번 엽니다.
             * @details 멈추는 길(툴바 · Session 탭 · `netplay.stop`)이 셋이고 툴바(GUI 층)는 이 창(Panels 층)을 include 하지 못하므로, 창이 닫혀 있어도 도는 단계에서 묻는다.
             */
            static void openMergedNetPlayTrace()
            {
                const AbsolutePath mergedTracePath = ProfilerViewModel::takeMergedNetPlayTrace();
                if ( mergedTracePath.empty() == false )
                    (void)ProfilerPanel::openTraceInTimeline( getInEditorScope<EditorPanelCollectionSubsystem>(), mergedTracePath ); // 실패 이유는 그 함수가 로그에 남긴다
            }

            /** @brief 태그별 메모리 통계 표입니다. */
            static void drawMemoryTagTable( const ProfilerMemoryViewState& state )
            {
                const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "MemoryStatsTable", { { "Tag" }, { "Current Bytes" }, { "Share" }, { "Current Count" }, { "Total Allocated" } },
                                                                                 ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable );
                if ( table.isOpen() == false )
                    return;

                string bytesText;
                string totalText;

                // 행은 살아 있는 바이트가 큰 태그부터다(`ProfilerViewModel::gatherMemory`).
                const uint64 liveBytes = state._liveBytes;
                for ( const ProfilerMemoryTagRow& row : state._listTag )
                {
                    const MemoryTag           tag   = row._tag;
                    const MemoryProfileStats& stats = row._stats;

                    const uint64 currentBytes = stats._currentAllocatedBytes;
                    bytesText                 = StringUtil::formatByteSize( currentBytes );
                    totalText                 = StringUtil::formatByteSize( stats._totalAllocatedBytes );

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Text( "%s", getMemoryTagName( tag ) );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%s", bytesText.c_str() );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%.1f%%", liveBytes == 0 ? 0.0 : static_cast<float64>( currentBytes ) * constant::ratio::kPercent<float64> / static_cast<float64>( liveBytes ) );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%u", static_cast<uint32>( stats._currentAllocationCount ) );
                    ImGui::TableNextColumn();

                    ImGui::Text( "%s", totalText.c_str() );
                }
            }

            /**
             * @brief 누수 측정 창(`MemoryLeakSpan`)을 열고 닫아 `FullStacks` 보고서를 보입니다.
             * @details 기동 뒤 기준선 창은 보통 열려 있어(`TagTotals`) 두 번째 창을 열 수 없다. 그래서 단추 하나가 "열려 있으면 닫아 보고서를 받고, 곧바로 `FullStacks` 로 다시 연다"를
             *          한다 — 종료 보고(`DiagnosticsSubsystem`)가 늘 열린 창을 닫으므로 창이 없는 채로 남지 않는다. `FullStacks` 는 할당마다 스택을 잡아 느려진다(켠 뒤부터 새로 태어난 블록만 잰다).
             */
            static void drawLeakSpan( bool bOpen, LeakSpanReport& inoutReport )
            {
                ImGui::TextUnformatted( bOpen ? "Leak window: open" : "Leak window: closed" );
                ImGui::SameLine();
                if ( EditorWidgets::drawButton( { EditorButtonKind::Text, bOpen ? "Report And Restart As FullStacks" : "Open FullStacks Window" } ) )
                    ProfilerViewModel::restartLeakSpan( inoutReport );
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdTip", "FullStacksRecordsTheCallStackOfEvery" ) );
                if ( inoutReport._bValid == false )
                {
                    ImGui::TextDisabled( "%s", SW_LOCKEY( "EdText", "NoLeakReportYet" ) );
                    return;
                }

                fixed_string<constant::buffer::kMax128> summary;
                formatstring( summary, "%# B in %# blocks, %# rounds (%# blocks from other threads)", inoutReport._totalBytes, inoutReport._totalBlockCount,
                              inoutReport._roundCount, inoutReport._foreignThreadBlockCount );
                ImGui::TextUnformatted( summary.c_str() );
                const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "LeakWindowTable", { { "Bytes (Blocks)" }, { "Round" }, { "Tag" }, { "First Frame" } },
                                                                                 ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable );
                if ( table.isOpen() == false )
                    return;
                uint32 displayCount = 0;
                for ( const LeakSpanEntry& entry : inoutReport._listEntry )
                {
                    if ( displayCount++ >= LeakSpanReport::kDefaultMaxPrintedEntry )
                        break;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    fixed_string<constant::buffer::kMax64> sizeBuffer;
                    formatstring( sizeBuffer, "%# B (%# blocks)", entry._bytes, entry._blockCount );
                    ImGui::TextUnformatted( sizeBuffer.c_str() );
                    ImGui::TableNextColumn();
                    ImGui::Text( "%u", static_cast<uint32>( entry._bornRound ) );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( getMemoryTagName( entry._tag ) );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( entry._firstFrame.empty() ? "(TagTotals window: no stack)" : entry._firstFrame.c_str() );
                }
            }

            /** @brief 살아 있는 할당이 큰 호출 스택 표입니다(최대 100 개). */
            static void drawTopCallStacks( ProfilerMemoryViewState& inoutState )
            {
                const vector<CallStackAllocationStats>& listTopStack = inoutState._listTopStack;
                if ( listTopStack.empty() )
                {
                    ImGui::TextUnformatted( SW_LOCKEY( "EdText", "NoDetailedCallStackDataAvailableOrAll" ) );
                    return;
                }
                const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "CallStackTable", { { "Bytes (Count)" }, { "Tag" }, { "Call Stack" } },
                                                                                 ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable );
                if ( table.isOpen() == false )
                    return;

                constexpr uint32 kMaxShownCallStack = 100;
                uint32           displayCount       = 0;
                for ( const CallStackAllocationStats& info : listTopStack )
                {
                    if ( displayCount++ >= kMaxShownCallStack )
                        break;

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    fixed_string<constant::buffer::kMax64> allocBuffer;
                    formatstring( allocBuffer, "%# B (%# allocs)", info._currentBytes, info._currentCount );
                    ImGui::TextUnformatted( allocBuffer.c_str() );

                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( getMemoryTagName( info._tag ) );

                    ImGui::TableNextColumn();

                    // 호출 스택을 펼쳐 볼 수 있도록 트리로 만든다. 같은 스택이 태그마다 한 줄씩이라 위젯 ID 에 태그를 넣는다.
                    StringBuilder<constant::buffer::kMax256> treeLabelBuilder;
                    treeLabelBuilder.appendFormat( "Stack Hash: %#", info._stack._hash );
                    treeLabelBuilder.append( "##" );
                    treeLabelBuilder.append( getMemoryTagName( info._tag ) );
                    string treeLabel = treeLabelBuilder.toString();
                    if ( const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Node, treeLabel.c_str() } ) )
                    {
                        // 심볼 변환은 전역 잠금을 잡는다 — 표를 새로 뜰 때까지 글을 다시 쓴다.
                        string& stackText = inoutState._mapStackText[info._stack._hash];
                        if ( stackText.empty() )
                            stackText = CallStackCapture::symbolize( info._stack );
                        ImGui::TextUnformatted( stackText.c_str() );
                    }
                }
            }
        };
    } // namespace

    SW_EDITOR_PANEL( ProfilerPanel, ProfilerPanel::kPanelID, EditorPanelCategory::Core, Profiler );
    // 패널보다 앞 — 이번 프레임에 연 창이 그대로 그려진다(`EditorFrameStepOrder::kCommands` 와 같은 위치).
    SW_EDITOR_FRAME_STEP( ProfilerOpenMergedNetPlayTrace, "profiler.openMergedNetPlayTrace", EditorFrameStepOrder::kCommands + 10,
                          &ProfilerPanelInternal::openMergedNetPlayTrace );

    ProfilerPanel::ProfilerPanel()
        : EditorPanel( EditorPanelOpenState::Closed )
        , _capture{}
        , _timeline{}
        , _timelineState{}
        , _performance{}
        , _viewModel{}
        , _sceneState{}
        , _arrScratchSeries{}
        , _arrFilter{}
        , _memoryState{}
        , _leakReport{}
    {
    }

    void ProfilerPanel::drawContent()
    {
        _capture.update();

        if ( const ScopedEditorTab tabBar = EditorWidgets::beginTabBar( "ProfilerTabs" ) )
        {
            if ( const ScopedEditorTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "CPUScopes" ) ) )
                drawScopeTab( ProfilerScopeKind::CPU );
            if ( const ScopedEditorTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "GPUPasses" ) ) )
                drawScopeTab( ProfilerScopeKind::GPU );
            if ( const ScopedEditorTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Counters" ) ) )
                drawScopeTab( ProfilerScopeKind::Counter );
            const ImGuiTabItemFlags timelineFlags = _timeline.takeTimelineTabRequest() ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            {
                const ScopedEditorTab timelineTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Timeline" ), timelineFlags );
                EditorAutomationTags::record( "profiler.timeline.tab" );
                if ( timelineTab )
                    drawTimelineTab();
            }
            {
                const ScopedEditorTab callTreeTab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "CallTree" ) );
                EditorAutomationTags::record( "profiler.callTree.tab" );
                if ( callTreeTab )
                    drawCallTreeTab();
            }
            if ( const ScopedEditorTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "PerformanceScene" ) ) )
                drawPerformanceTab();
            if ( const ScopedEditorTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "Memory" ) ) )
                drawMemoryTab();
            if ( const ScopedEditorTab tab = EditorWidgets::beginTabItem( SW_LOCKEY( "EdSection", "GPUMemory" ) ) )
                drawGPUMemoryTab();
        }
    }

    void ProfilerPanel::onPanelClosed()
    {
        _capture.releaseProfiler();
    }

    void ProfilerPanel::drawScopeTab( ProfilerScopeKind kind )
    {
        drawCaptureHistoryControls();
        drawExternalProfilerControls();
        drawFrameGraph();
        ImGui::Separator();
        drawScopeTable( kind );
    }

    void ProfilerPanel::drawCaptureHistoryControls()
    {
        bool bCollect = _capture.isCollecting();
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdLabel", "Collect" ), &bCollect } ) )
            _capture.setCollect( bCollect );
        // 창 크기 · 모은 프레임 수는 도구줄에 늘 펼치지 않고 Collect 툴팁에 둔다 — 도구줄이 두 줄로 넘쳤다(유니티 Profiler 도 프레임 수는 호버로 본다).
        const ProfilerScopeHistory& history        = _capture.getHistory();
        const uint64                capturedFrames = MathUtil::min( history.getCapturedFrameCount(), static_cast<uint64>( UINT32_MAX ) );
        if ( EditorWidgets::isTooltipHovered() )
            EditorWidgets::showTooltip( SW_LOCKEYFORMAT( "EdFormat", "FramesWindowCaptured", TextArgumentList().addInteger( "windowFrame", static_cast<int64>( history.getFrameCapacity() ) ).addInteger( "capturedFrames", static_cast<int64>( capturedFrames ) ) ).c_str() );
        if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdVerb", "Clear" ) } ) )
            _capture.clear();
        EditorAutomationTags::record( "profiler.capture.clear" );

        // 정지, 스파이크, 캡처 파일을 다룬다. 유니티 Profiler 의 Record 끄기, 언리얼의 stat hitches, Save/Load 에 해당한다.
        if ( _capture.isPaused() )
        {
            if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "Resume" ), SW_LOCKEY( "EditorProfiler", "ResumeCapture" ) ) ) )
                _capture.resume();
        }
        else if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "Pause" ) } ) )
        {
            _capture.pause();
        }
        EditorAutomationTags::record( "profiler.capture.pause" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( SW_LOCKEY( "EdLabel", "PauseOnSpike" ) ) );
        bool bPauseOnSpike = _capture.isPauseOnSpike();
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdLabel", "PauseOnSpike" ), &bPauseOnSpike } ) )
            _capture.setPauseOnSpike( bPauseOnSpike );
        EditorAutomationTags::record( "profiler.capture.pauseOnSpike" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "PauseOnSpike" ) );
        EditorChrome::sameLineIfFits( EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "FieldNumberEm" ) ) );
        EditorWidth::em( SW_THEME_METRIC( "Layout", "FieldNumberEm" ) ).applyToNextItem();
        EditorWidgets::dragFloat( SW_WIDGET_ID( "##spikeMs" ), &_capture.editSpikeThresholdMs(), EditorWidgets::kDefaultDragSpeed, ProfilerPanelInternal::kMinSpikeMs, ProfilerPanelInternal::kMaxSpikeMs, "%.1f ms" );
        EditorAutomationTags::record( "profiler.capture.spikeMs" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "SpikeThreshold" ) );
        if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCKEY( "EdVerb", "Save" ), SW_LOCKEY( "EditorProfiler", "SaveCapture" ) ) ) )
            (void)_capture.saveCapture(); // 결과는 모델이 로그에 남긴다
        EditorAutomationTags::record( "profiler.capture.save" );
        if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCKEY( "EdVerb", "Load" ), SW_LOCKEY( "EditorProfiler", "LoadCapture" ) ) ) )
            (void)_capture.loadCapture(); // 결과는 모델이 로그에 남긴다
        EditorAutomationTags::record( "profiler.capture.load" );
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
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( TracyProfilerBackend::isCompiled() == false );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "OpenTracy" ) } ) )
                _viewModel.openTracyViewer();
        }
        if ( _viewModel.getTracyError().empty() == false )
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Error" ) ), "%s", _viewModel.getTracyError().c_str() );

        // RenderDoc 으로 GPU 프레임을 캡처한다(네 백엔드 모두). 붙어 있지 않으면 버튼이 회색이고 이유를 툴팁으로 보여 준다.
        EditorWidgets::drawToolbarSeparator();
        const bool bRenderDoc = RenderDocCapture::isAvailable();
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bRenderDoc == false );
            if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "RenderDocCapture" ) } ) )
                RenderDocCapture::triggerCapture();
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "RenderDocCapture" ) );
            if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "OpenUI" ), SW_LOCKEY( "EditorProfiler", "RenderDocOpenUI" ) ) ) && RenderDocCapture::launchReplayUI() == false )
                SW_LOG_WARNING_ID( "ProfilerPanel.RenderDocReplayUICould", "RenderDoc replay UI could not be started" );
        }
        if ( bRenderDoc == false )
            EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "RenderDocNotAttached" ) );
    }

    void ProfilerPanel::drawRecordingControls( ProfilerRecordingView view )
    {
        const bool bTimeline = view == ProfilerRecordingView::Timeline;
        if ( EditorWidgets::drawButton( { EditorButtonKind::Text, ProfilerTimelineViewModel::isRecording() ? "Stop Recording" : "Record" } ) )
            _timeline.toggleRecording( _capture, view );
        EditorAutomationTags::record( bTimeline ? "profiler.timeline.record" : "profiler.callTree.record" );
        EditorWidgets::drawTooltip( bTimeline ? SW_LOCKEY( "EditorProfiler", "TimelineRecord" ) : SW_LOCKEY( "EditorProfiler", "CallTreeRecord" ) );

        ImGui::SameLine();
        ImGui::TextUnformatted( SW_LOCKEY( "EdText", "Frames" ) );
        const ScopedEditorID idScope( bTimeline ? "timelineFrames" : "callTreeFrames" );
        for ( const uint32 frameChoice : ProfilerTimelineViewModel::kArrFrameChoice )
        {
            fixed_string<constant::buffer::kMax16> label;
            formatstring( label, "%#", frameChoice );
            EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( label.c_str() ) );
            if ( EditorWidgets::drawToggle( { EditorToggleKind::Radio, label.c_str(), nullptr, _timeline.getFrameCount() == frameChoice } ) )
                _timeline.setFrameCount( frameChoice );
        }
        bool                  bFrozen     = bTimeline ? _timeline.isTimelineFrozen() : _timeline.isCallTreeFrozen();
        const EditorIconLabel freezeLabel = EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdWidget", "Freeze" ), bTimeline ? "Freeze" : "Freeze##callTree" );
        EditorChrome::sameLineIfFits( EditorChrome::measureCheckbox( freezeLabel ) );
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, freezeLabel, &bFrozen } ) )
        {
            if ( bTimeline )
                _timeline.setTimelineFrozen( bFrozen );
            else
                _timeline.setCallTreeFrozen( bFrozen );
        }
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "Freeze" ) );
    }

    void ProfilerPanel::drawTimelineToolbar()
    {
        drawRecordingControls( ProfilerRecordingView::Timeline );
        if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "Fit" ), SW_LOCKEY( "EditorProfiler", "Fit" ) ) ) )
            _timeline.fit();
        if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "SaveTrace" ), SW_LOCKEY( "EditorProfiler", "SaveTrace" ) ) ) )
            _timeline.saveTrace();
        EditorAutomationTags::record( "profiler.timeline.saveTrace" );
        ImGui::NewLine();
        drawTraceControls();
        ImGui::SameLine();
        ImGui::TextDisabled( "| wheel = zoom, drag = pan, deep analysis: Tracy" );
    }

    void ProfilerPanel::drawTimelineTab()
    {
        const bool bRecording = ProfilerTimelineViewModel::isRecording();
        drawTimelineToolbar();

        _timeline.collect();
        const vector<ProfilerTimelineThread>& listDraw = _timeline.getDrawThreads();
        if ( listDraw.empty() )
        {
            ImGui::TextDisabled( "%s", bRecording ? "Waiting for frames..." : "Press Record to capture the last frames per thread, or Load Trace." );
            return;
        }
        drawTimelineCanvas( listDraw );
    }

    bool ProfilerPanel::openTraceInTimeline( EditorPanelCollectionSubsystem& panelManager, const AbsolutePath& path )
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
        if ( EditorWidgets::drawButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "LoadTrace" ) } ) && _timeline.loadLatestTrace() == false )
            SW_LOG_WARNING_ID( "ProfilerPanel.TraceStatus", "%#", _timeline.getTraceStatus() );
        EditorAutomationTags::record( "profiler.timeline.loadTrace" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorProfiler", "LoadTrace" ) );
        if ( _timeline.hasLoadedTrace() )
        {
            if ( EditorWidgets::drawInlineButton( EditorButtonDesc::labeled( EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "Unload" ), SW_LOCKEY( "EditorProfiler", "UnloadTrace" ) ) ) )
                _timeline.unloadTrace();
            EditorAutomationTags::record( "profiler.timeline.unloadTrace" );
        }
        ImGui::SameLine();
        constexpr float32 kTraceSearchColumns = 20.0f; ///< 글자 칸 수
        EditorWidgets::drawSearchField( "##traceSearch", _timeline.editTraceSearch(), constant::buffer::kMax128, SW_LOCKEY( "EditorProfiler", "FindScopeHint" ), EditorWidth::columns( kTraceSearchColumns ), false, "profiler.timeline.traceSearch" );
        if ( _timeline.getTraceStatus().empty() == false )
            ImGui::TextDisabled( "%s", _timeline.getTraceStatus().c_str() );
    }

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
            float32                               _laneLines;    ///< 겹 하나의 높이(글자 줄)
            const ProfilerTimelineRect*           _pHoveredRect; ///< 마우스 아래 구간(없으면 nullptr)

            ProfilerThreadTracks( const ProfilerTimelineViewModel& timeline, const vector<ProfilerTimelineThread>& listThread, float32 laneLines )
                : _timeline{ timeline }
                , _listThread{ listThread }
                , _laneLines{ laneLines }
                , _pHoveredRect{ nullptr }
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
                auto it = VectorUtil::lowerBoundBy<&ProfilerTimelineRect::_threadIndex>( listRect, thread );
                for ( ; it != listRect.end() && it->_threadIndex == thread; ++it )
                {
                    const ProfilerTimelineRect&  rect  = *it;
                    const ProfilerTimelineEvent& event = _listThread[rect._threadIndex]._listEvent[rect._eventIndex];
                    const ImVec2                 minPoint{ area._left + rect._x0, area._top + static_cast<float32>( rect._depth ) * laneHeight };
                    const ImVec2                 maxPoint{ area._left + rect._x1, minPoint.y + laneHeight - 1.0f };
                    const utf8*                  pName     = _timeline.findSlotName( event._slot );
                    ImU32                        slotColor = ProfilerPanelInternal::computeSlotColor( event._slot );
                    // 검색어가 있으면 일치하는 구간만 또렷하게 두고 나머지는 흐리게 한다.
                    if ( rect._bMatched == SW_FALSE )
                        slotColor = ( slotColor & ProfilerPanelInternal::kColorChannelMask ) | ( ProfilerPanelInternal::kBackgroundSlotAlpha << IM_COL32_A_SHIFT );
                    pDrawList->AddRectFilled( minPoint, maxPoint, slotColor );
                    if ( rect._bShowsLabel == SW_TRUE && pName != nullptr )
                    {
                        const ImVec4 clip( minPoint.x, minPoint.y, maxPoint.x, maxPoint.y );
                        pDrawList->AddText( nullptr, 0.0f, ImVec2{ minPoint.x + inset, minPoint.y + inset }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "TextOnFill" ) ), pName, nullptr, 0.0f, &clip );
                    }
                    const bool bMouseInside = minPoint.x <= mouse.x && mouse.x <= maxPoint.x && minPoint.y <= mouse.y && mouse.y <= maxPoint.y;
                    if ( bHovered && bMouseInside )
                        _pHoveredRect = &rect;
                }
                constexpr float32 kFrameBoundaryAlpha = 0.63f;
                const ImU32       boundaryColor       = EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Text" ).withAlpha( kFrameBoundaryAlpha ) );
                for ( const uint64 frameBegin : _timeline.getFrameBegins() )
                {
                    const float32 lineX = area._left + ProfilerTimelineLayout::computeX( frameBegin, _timeline.getViewBegin(), _timeline.getViewEnd(), area._right - area._left );
                    pDrawList->AddLine( ImVec2{ lineX, area._top }, ImVec2{ lineX, area._bottom }, boundaryColor, 1.0f );
                }
            }
        };
    } // namespace

    void ProfilerPanel::drawTimelineTooltip( const vector<ProfilerTimelineThread>& listThread, const ProfilerTimelineRect& hoveredRect )
    {
        const ProfilerTimelineEvent& event   = listThread[hoveredRect._threadIndex]._listEvent[hoveredRect._eventIndex];
        const utf8*                  pName   = _timeline.findSlotName( event._slot );
        const ScopedEditorPopup      tooltip = EditorInputGUI::beginTooltip();
        if ( tooltip.isOpen() == false )
            return;
        ImGui::TextUnformatted( pName != nullptr ? pName : "?" );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Depth", TextArgumentList().addDecimal( "endNanos", static_cast<float64>( static_cast<float64>( event.getDurationNanoseconds() ) / constant::time::kNanosecondsPerMicrosecond ), 1 ).addInteger( "depth", static_cast<int64>( event._depth ) ) ).c_str() );
        ImGui::TextDisabled( "%s", listThread[hoveredRect._threadIndex]._name.c_str() );
        // 같은 구간(같은 스레드, 같은 슬롯)의 횟수, 합계, 최대를 구한다. 어느 구간이 늘었는지 한눈에 볼 수 있다.
        uint32  sameCount{ 0 };
        float64 sameTotalUs{ 0.0 };
        float64 sameMaxUs{ 0.0 };
        for ( const ProfilerTimelineEvent& other : listThread[hoveredRect._threadIndex]._listEvent )
        {
            if ( other._slot != event._slot )
                continue;
            const float64 micros = static_cast<float64>( other.getDurationNanoseconds() ) / constant::time::kNanosecondsPerMicrosecond;
            ++sameCount;
            sameTotalUs += micros;
            sameMaxUs = MathUtil::max( sameMaxUs, micros );
        }
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "SameScopeHereX", TextArgumentList().addInteger( "sameCount", static_cast<int64>( sameCount ) ).addDecimal( "sameTotalUs", static_cast<float64>( sameTotalUs ), 1 ).addDecimal( "sameMaxUs", static_cast<float64>( sameMaxUs ), 1 ) ).c_str() );
    }

    void ProfilerPanel::drawTimelineCanvas( const vector<ProfilerTimelineThread>& listThread )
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
        ProfilerThreadTracks       tracks{ _timeline, listThread, ( lineHeight + ProfilerPanelInternal::kTimelineLanePadding.toScreen() ) / lineHeight };
        const EditorTimelineResult result = timeline.drawTracks( _timelineState, tracks );
        if ( tracks._pHoveredRect != nullptr )
            drawTimelineTooltip( listThread, *tracks._pHoveredRect );
        if ( result._zoomFactor != 1.0f )
            _timeline.zoom( result._zoomAnchor * trackWidth, trackWidth, result._zoomFactor );
        if ( result._scrollDelta != 0.0 && span > 0.0 )
            _timeline.pan( static_cast<float32>( -result._scrollDelta / span * static_cast<float64>( trackWidth ) ), trackWidth );
    }
    void ProfilerPanel::drawFrameGraph()
    {
        // 축 상한은 모든 줄의 최댓값이라 먼저 모두 담고(계열마다 한 번) 그린다. 없는 계열은 빈 채다.
        float32 maxMicro{ static_cast<float32>( constant::time::kMicrosecondsPerMillisecond ) };
        for ( uint32 series = 0; series < kFrameSeriesCount; ++series )
        {
            if ( _capture.getHistory().copySeries( kArrFrameSeriesName[series], _arrScratchSeries[series] ) == false )
                continue;
            for ( const float32 value : _arrScratchSeries[series] )
            {
                maxMicro = MathUtil::max( maxMicro, value );
            }
        }
        const float32 maxMs = maxMicro / constant::time::kMicrosecondsPerMillisecond;
        for ( uint32 series = 0; series < kFrameSeriesCount; ++series )
        {
            const utf8*      pSeriesName = kArrFrameSeriesName[series];
            vector<float32>& listSeries  = _arrScratchSeries[series];
            if ( listSeries.empty() )
            {
                ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "NoSamples", TextArgumentList().addText( "seriesName", pSeriesName ) ).c_str() );
                continue;
            }
            for ( float32& value : listSeries )
            {
                value /= static_cast<float32>( constant::time::kMicrosecondsPerMillisecond );
            }
            fixed_string<constant::buffer::kMax64> overlay;
            formatTruncated( overlay, "%# %# ms", pSeriesName,
                             Fmt( static_cast<float64>( listSeries.back() ), Format().precision( 2 ) ) );
            // 이름은 그래프 안 머리글(overlay)에만 둔다 — ImGui 이름표를 주면 오른쪽에 같은 이름이 한 번 더 붙고 그래프가 창 폭의 2/3 에서 멈췄다.
            StringBuilder<constant::buffer::kMax64> plotID; // 이름이 곧 ImGui id 라 자르지 않는다
            plotID.append( "##" );
            plotID.append( pSeriesName );
            EditorWidth::fill().applyToNextItem();
            EditorWidgets::plotLines( plotID.c_str(), listSeries.data(), static_cast<int32>( listSeries.size() ), 0, overlay.c_str(), 0.0f,
                                      maxMs, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, ProfilerPanelInternal::kScopePlotLines ) ) ) );
            // 그래프의 한 프레임을 누르면 테이블의 "Last" 가 그 프레임 값이 된다. 유니티 Profiler 의 프레임 선택과 같다. 선택한 프레임에는 세로줄을 그린다.
            const ImVec2  plotMin    = ImGui::GetItemRectMin();
            const ImVec2  plotMax    = ImGui::GetItemRectMax();
            const float32 frameWidth = ( plotMax.x - plotMin.x ) / static_cast<float32>( listSeries.size() );
            if ( EditorInputGUI::wasItemClicked() && frameWidth > 0.0f )
            {
                const int32 clicked   = static_cast<int32>( ( EditorInputGUI::getPointerState()._position._x - plotMin.x ) / frameWidth );
                const int32 lastIndex = static_cast<int32>( listSeries.size() ) - 1;
                _capture.selectFrameOffset( static_cast<uint32>( lastIndex - MathUtil::clamp( clicked, 0, lastIndex ) ) );
            }
            EditorAutomationTags::recordFormat( "profiler.graph.%#", pSeriesName );
            const uint32 frameOffset = _capture.getSelectedFrameOffset();
            if ( frameOffset > 0 )
            {
                const float32 lineX = plotMax.x - ( static_cast<float32>( frameOffset ) + 0.5f ) * frameWidth;
                ImGui::GetWindowDrawList()->AddLine( ImVec2{ lineX, plotMin.y }, ImVec2{ lineX, plotMax.y }, EditorColorUtil::toImU32( SW_THEME_COLOR( "Base", "Highlight" ) ) );
            }
        }
        if ( _capture.getSelectedFrameOffset() > 0 )
        {
            ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Warning" ) ), "%s", SW_LOCKEYFORMAT( "EdFormat", "LastColumnShowsThe", TextArgumentList().addInteger( "selectedFrameOffset", static_cast<int64>( _capture.getSelectedFrameOffset() ) ) ).c_str() );
            if ( EditorWidgets::drawInlineButton( { EditorButtonKind::SmallText, SW_LOCKEY( "EdText", "Latest" ) } ) )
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
        formatTruncated( lastHeader, "Last%#", pUnit );
        formatTruncated( averageHeader, "Avg%#", pUnit );
        formatTruncated( p50Header, "p50%#", pUnit );
        formatTruncated( p99Header, "p99%#", pUnit );
        formatTruncated( maxHeader, "Max%#", pUnit );
        const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##profilerScopes",
                                                                         { EditorTableColumn::stretch( "Scope", ProfilerPanelInternal::kScopeColumnWeight ).withUserID( static_cast<uint32>( ProfilerSortColumn::Name ) ),
                                                                           EditorTableColumn::stretch( lastHeader.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::Last ) ),
                                                                           EditorTableColumn::stretch( averageHeader.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::Average ) ),
                                                                           EditorTableColumn::stretch( p50Header.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::P50 ) ),
                                                                           EditorTableColumn::stretch( p99Header.c_str(), 1.0f, ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending ).withUserID( static_cast<uint32>( ProfilerSortColumn::P99 ) ),
                                                                           EditorTableColumn::stretch( maxHeader.c_str(), 1.0f ).withUserID( static_cast<uint32>( ProfilerSortColumn::Max ) ),
                                                                           EditorTableColumn::stretch( "Frames", ProfilerPanelInternal::kFramesColumnWeight, ImGuiTableColumnFlags_NoSort ) },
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

        const vector<ProfilerScopeRow>& listRow = _capture.syncRows( kind, _arrFilter );
        EditorVirtualList               list( static_cast<int32>( listRow.size() ) ); // 스코프 수만큼 줄이 늘어도 보이는 줄만 그린다
        while ( list.step() )
        {
            for ( int32 rowIndex = list.getBegin(); rowIndex < list.getEnd(); ++rowIndex )
            {
                const ProfilerScopeRow& row = listRow[static_cast<size_t>( rowIndex )];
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
        }
        if ( listRow.empty() )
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
        // ImGui 는 이어진 배열을 받으므로 링을 오래된 것부터 한 줄로 펴서 그린다(위 `_arrScratchSeries` 와 같다).
        float32 arrFrameTime[ProfilerPerformanceViewModel::kHistoryCount];
        uint32  frameTimeCount{ 0 };
        for ( const float32 value : _performance.getHistory() )
        {
            arrFrameTime[frameTimeCount++] = value;
        }
        EditorWidgets::plotLines( "##frameTime", arrFrameTime, static_cast<int32>( frameTimeCount ), 0,
                                  "Frame Time (ms)", 0.0f, ProfilerPanelInternal::kFrameGraphMaxMilliseconds, EditorSize::measured( EditorChrome::measureTextExtent( EditorTextExtent::ofText( 0.0f, ProfilerPanelInternal::kFrameGraphLines ) ) ) );

        ImGui::Separator();

        drawSceneDistributionSection();

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "AssetKindSummary" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            _performance.pollCatalog();
            if ( EditorWidgets::drawButton( { EditorButtonKind::Text, SW_LOCKEY( "EdText", "ScanAssets" ) } ) )
                _performance.requestCatalogScan();

            for ( const EditorAssetKindCount& row : _performance.getKindCounts()._listKindCount )
            {
                ImGui::BulletText( "%s: %zu", row._pLabel, row._count );
            }
        }

        ImGui::Separator();

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "TaskManagerConcurrency" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "WorkerThreads", TextArgumentList().addInteger( "workerCount", static_cast<int64>( ProfilerViewModel::getWorkerCount() ) ) ).c_str() );
            ImGui::BulletText( "Task System: Active" );
        }
    }

    void ProfilerPanel::drawSceneDistributionSection()
    {
        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "ActiveSceneComponentDistribution" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            _viewModel.gatherScene( _sceneState ); // 접힌 섹션은 씬을 훑지 않는다 — 펼쳤을 때만 모은다
            const ProfilerSceneViewState& stats = _sceneState;
            if ( stats._bHasScene != SW_FALSE )
            {

                ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "TotalGameObjectsRoots", TextArgumentList().addInteger( "objectCount", static_cast<int64>( stats._objectCount ) ).addInteger( "rootCount", static_cast<int64>( stats._rootCount ) ) ).c_str() );
                ImGui::BulletText( "%s", SW_LOCKEYFORMAT( "EdFormat", "TotalAttachedComponents", TextArgumentList().addInteger( "componentCount", static_cast<int64>( stats._componentCount ) ) ).c_str() );

                if ( stats._listRow.empty() )
                {
                    EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorProfiler", "NoComponents" ) );
                }
                else if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "CompDistributionTable", { { "Component Type" }, { "Active Instances" } }, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg ) )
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

        string bytesText;
        bytesText = StringUtil::formatByteSize( summary._trackedBytes );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Size", TextArgumentList().addText( "backendName", _gpuMemoryState._backendName.c_str() ).addText( "sizeBasis", getEnumName( summary._sizeBasis ) ) ).c_str() );
        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "TrackedOfUnknownSize", TextArgumentList().addText( "bytesBuf", bytesText.c_str() ).addInteger( "unknownSizeCount", static_cast<int64>( summary._unknownSizeCount ) ) ).c_str() );

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "TrackedMemoryByKind" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "GPUMemoryTable", { { "Kind" }, { "Live Bytes" }, { "Share" }, { "Count" }, { "Unknown Size" } },
                                                                                  ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable ) )
            {
                // 로그 보고와 같은 순서(바이트가 큰 항목부터)와 같은 이름을 쓴다. 크기 모름은 바이트 합에 넣지 않고 따로 센다.
                for ( const ProfilerGPUMemoryRow& row : _gpuMemoryState._listRow )
                {
                    const RHIMemoryKind       kind  = row._kind;
                    const RHIMemoryKindStats& stats = row._stats;
                    bytesText                       = StringUtil::formatByteSize( stats._liveBytes );
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( getEnumName( kind ) );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( bytesText.c_str() );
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

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "Driver" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            // 드라이버가 응답하지 않은 항목은 "Unknown" 으로 표시하고, 0 으로 대체하지 않는다.
            const RHIMemoryBudget& budget = summary._budget;
            string                 usageText;
            string                 budgetText;
            string                 availableText;
            usageText          = ProfilerPanelInternal::formatKnownBytes( budget._usageBytes, budget._bUsageKnown != SW_FALSE );
            budgetText         = ProfilerPanelInternal::formatKnownBytes( budget._budgetBytes, budget._bBudgetKnown != SW_FALSE );
            availableText      = ProfilerPanelInternal::formatKnownBytes( budget._availableBytes, budget._bAvailableKnown != SW_FALSE );
            const utf8* pScope = budget._bUsageKnown == SW_FALSE          ? ""
                               : budget._scope == RHIMemoryScope::Process ? " (this process)"
                                                                          : " (whole device, other processes included)";
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Usage", TextArgumentList().addText( "usageBuf", usageText.c_str() ).addText( "scope", pScope ) ).c_str() );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Budget", TextArgumentList().addText( "budgetBuf", budgetText.c_str() ) ).c_str() );
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "Available", TextArgumentList().addText( "availableBuf", availableText.c_str() ) ).c_str() );
            if ( summary._bOutsideKnown != SW_FALSE )
            {
                const bool bNegative = summary._outsideBytes < 0;
                bytesText            = StringUtil::formatByteSize( static_cast<uint64>( bNegative ? -summary._outsideBytes : summary._outsideBytes ) );
                ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "OutsideTrackerSwapChain", TextArgumentList().addText( "negative", bNegative ? "-" : "" ).addText( "bytesBuf", bytesText.c_str() ) ).c_str() );
            }
            else
            {
                ImGui::TextUnformatted( SW_LOCKEY( "EdText", "OutsideTrackerUnknownNoPerProcessDriverUsage" ) );
            }
        }
    }

    void ProfilerPanel::drawMemoryTab()
    {
        // 없을 수 있다: Shipping 은 진단을 켠 때만 메모리 프로파일러를 만든다(DiagnosticsSubsystem) — 안내 문구가 맞다.
        if ( ProfilerViewModel::gatherMemory( _memoryState ) == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorProfiler", "MemoryProfilerInactive" ) );
            return;
        }

        bool bTracking = _memoryState._bTracking != SW_FALSE;
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdLabel", "EnableMemoryTracking" ), &bTracking } ) )
            ProfilerViewModel::setMemoryTracking( bTracking );

        bool bDetailed = _memoryState._bDetailedTracking != SW_FALSE;
        if ( EditorWidgets::drawToggle( { EditorToggleKind::Checkbox, SW_LOCKEY( "EdLabel", "EnableDetailedCallStackTrackingHighOverhead" ), &bDetailed } ) )
            ProfilerViewModel::setDetailedMemoryTracking( bDetailed );

        ImGui::Separator();

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "GlobalStatisticsByTag" ), EditorTreeNodeFlags::DefaultOpen } ) )
            ProfilerPanelInternal::drawMemoryTagTable( _memoryState );

        ImGui::Separator();

        if ( bDetailed == false )
        {
            ImGui::TextUnformatted( SW_LOCKEY( "EdText", "DetailedCallStackTrackingIsDisabled" ) );
        }
        else if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "TopMemoryAllocationsByCallStack" ), EditorTreeNodeFlags::DefaultOpen } ) )
        {
            ProfilerViewModel::gatherTopCallStacks( _memoryState );
            ProfilerPanelInternal::drawTopCallStacks( _memoryState );
        }

        ImGui::Separator();

        if ( const ScopedEditorTreeNode section = EditorWidgets::drawTreeNode( { EditorTreeNodeKind::Header, SW_LOCKEY( "EdSection", "LeakWindowBlocksBornInTheWindow" ) } ) )
            ProfilerPanelInternal::drawLeakSpan( _memoryState._bLeakSpanOpen != SW_FALSE, _leakReport );
    }
    void ProfilerPanel::drawCallTreeTab()
    {
        const bool bRecording = ProfilerTimelineViewModel::isRecording();
        drawRecordingControls( ProfilerRecordingView::CallTree );

        _timeline.updateCallTree();
        const ProfilerCallTreeVisibleRange& callTree = _timeline.getCallTree();
        if ( callTree.getRoots().empty() )
        {
            ImGui::TextDisabled( "%s", bRecording ? "Waiting for frames..." : "Press Record to fold the last frames into a call tree." );
            return;
        }

        const ImGuiTableFlags   flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
        const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##profilerCallTree",
                                                                         { EditorTableColumn::stretch( "Scope", ProfilerPanelInternal::kCallTreeScopeColumnWeight ),
                                                                           EditorTableColumn::stretch( "Total (ms)", 1.0f ),
                                                                           EditorTableColumn::stretch( "Self (ms)", 1.0f ),
                                                                           EditorTableColumn::stretch( "Calls", ProfilerPanelInternal::kCallsColumnWeight ) },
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
                ImGui::TextColored( EditorColorUtil::toImVec4( SW_THEME_COLOR( "Signal", "Info" ) ), "%s", listThreadName[threadIndex].c_str() );
            }
            drawCallTreeNode( root );
        }
    }

    void ProfilerPanel::drawCallTreeNode( uint32 nodeIndex )
    {
        const ProfilerCallTreeVisibleRange& callTree = _timeline.getCallTree();
        const vector<ProfilerCallNode>&     listNode = callTree.getNodes();
        const ProfilerCallNode&             node     = listNode[nodeIndex];
        if ( node._callCount == 0 ) // 창을 벗어난 프레임에서만 불린 경로 — 노드는 남지만 보이지 않는다
            return;
        const utf8* pName = _timeline.findSlotName( node._slot ); // 호출 트리는 살아 있는 녹화의 슬롯만 든다
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const ScopedEditorID idScope( static_cast<int32>( nodeIndex ) );
        {
            const bool          bLeaf     = node._firstChild == ProfilerCallNode::kNoParent;
            EditorTreeNodeFlags treeFlags = EditorTreeNodeFlags::SpanFullWidth;
            // 바깥쪽 두 단계는 펼쳐 둔다. 프레임과 큰 단계가 바로 보이게 하기 위해서다.
            if ( node._depth < 2 )
                treeFlags |= EditorTreeNodeFlags::DefaultOpen;
            EditorTreeNodeDesc treeDesc{ EditorTreeNodeKind::Node, pName != nullptr ? pName : "?", treeFlags };
            treeDesc._bLeaf                       = bLeaf;
            const ScopedEditorTreeNode treeNode   = EditorWidgets::drawTreeNode( treeDesc );
            const float64              frameCount = static_cast<float64>( MathUtil::max( callTree.getFrameCount(), 1u ) ); // 채워지는 동안은 창 크기보다 적다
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
