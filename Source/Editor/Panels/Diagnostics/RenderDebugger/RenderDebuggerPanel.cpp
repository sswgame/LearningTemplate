#include "pch.h"

#include "Editor/Panels/Diagnostics/RenderDebugger/RenderDebuggerPanel.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorNodeGraphID.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Rendering/Renderer/Frame/View/OcclusionTileSnapshot.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <imgui.h>
#include <imgui-node-editor/imgui_node_editor.h>

namespace sw::editor
{
    SW_EDITOR_PANEL( RenderDebuggerPanel, RenderDebuggerPanel::kPanelID, EditorPanelCategory::Tool, RenderDebugger );

    namespace ed = ax::NodeEditor;

    namespace
    {
        struct RenderDebuggerPanelInternal
        {
            static constexpr EditorTextExtent kInitialSize       = EditorTextExtent::ofText( 120.0f, 34.0f ); ///< 떠 있는 창으로 처음 열 때의 크기(글자 칸 · 줄)
            static constexpr float32          kEventListColumns  = 46.0f;                                     ///< 기록 목록 폭(글자 칸 수) — 패스 이름 · 번호 · 인덱스 수
            static constexpr float32          kBufferListColumns = 36.0f;                                     ///< 버퍼 목록 폭(글자 칸 수)
            static constexpr float32          kTileCellMax       = 12.0f;                                     ///< 가림 타일 칸 한 변의 위 한계(px)
            static constexpr int32            kTableFlags        = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
            static constexpr int32            kDepthDecimals     = 4;  ///< 깊이 값의 소수 자리(가림 타일 요약)
            static constexpr int32            kStepForward       = 1;  ///< 다음 단추 — 기록 한 칸 앞
            static constexpr int32            kStepBackward      = -1; ///< 이전 단추 — 기록 한 칸 뒤
        };
    } // namespace

    RenderDebuggerPanel::RenderDebuggerPanel()
        : EditorPanel( EditorPanelOpenState::Closed, RenderDebuggerPanelInternal::kInitialSize )
        , _viewModel{}
        , _pState{ nullptr }
        , _nodeGraph{ &ed::SetCurrentEditor }
        , _placedLayoutSerial{ 0 }
        , _drawnGraphNodeCount{ 0 }
        , _selectedEvent{}
        , _listBufferCell{}
    {
        _selectedEvent.select( 0 ); // 기록이 오기 전에도 첫 기록이다
        _nodeGraph.setPinTypeColors( { SW_THEME_COLOR( "Graph", "FlowPin" ) } );
    }

    void RenderDebuggerPanel::shutdown()
    {
        _viewModel.setFrameDebuggerEnabled( false );
        _nodeGraph.shutdown();
    }

    int32 RenderDebuggerPanel::getStopEventIndex() const
    {
        return _pState != nullptr && _pState->_stopEvent.has_value() ? static_cast<int32>( *_pState->_stopEvent ) : kNoStopEvent;
    }

    uint32 RenderDebuggerPanel::getGraphPassCount() const
    {
        if ( _pState == nullptr || _pState->_graphIndex >= _pState->_listGraph.size() )
            return 0;
        return static_cast<uint32>( _pState->_listGraph[_pState->_graphIndex]._listPass.size() );
    }

    uint32 RenderDebuggerPanel::getBufferRowCount() const
    {
        if ( _pState == nullptr || _pState->_selectedBuffer.has_value() == false )
            return 0;
        return _pState->_bufferLayout.getRowCount( _pState->_bufferContent._bytes.size() );
    }

    void RenderDebuggerPanel::drawTab( const utf8* pLabel, const utf8* pMark, RenderDebuggerTab tab, void ( RenderDebuggerPanel::*pDrawTab )() )
    {
        const EditorWidgets::ScopedTab tabScope = EditorWidgets::beginTabItem( pLabel );
        EditorAutomationTags::record( pMark );
        if ( tabScope.isOpen() == false )
            return;
        if ( _pState->_tab != tab )
            _viewModel.selectTab( tab );
        ( this->*pDrawTab )();
    }

    void RenderDebuggerPanel::drawContent()
    {
        const RenderDebuggerViewModel::Sources sources = RenderDebuggerViewModel::findEditorSources();
        _pState                                        = &_viewModel.gather( sources );
        if ( sources._pRegistry == nullptr )
        {
            drawEmptyState( SW_LOCKEY( "EditorRenderDebug", "NoRenderer" ) );
            return;
        }

        if ( const EditorWidgets::ScopedTab tabBar = EditorWidgets::beginTabBar( "RenderDebuggerTabs" ) )
        {
            drawTab( SW_LOCKEY( "EditorRenderDebug", "FrameDebuggerTab" ), "renderDebugger.tab.frame", RenderDebuggerTab::FrameDebugger, &RenderDebuggerPanel::drawFrameDebuggerTab );
            drawTab( SW_LOCKEY( "EditorRenderDebug", "RenderGraphTab" ), "renderDebugger.tab.graph", RenderDebuggerTab::RenderGraph, &RenderDebuggerPanel::drawRenderGraphTab );
            drawTab( SW_LOCKEY( "EditorRenderDebug", "BuffersTab" ), "renderDebugger.tab.buffers", RenderDebuggerTab::Buffers, &RenderDebuggerPanel::drawBuffersTab );
            drawTab( SW_LOCKEY( "EditorRenderDebug", "OcclusionTab" ), "renderDebugger.tab.occlusion", RenderDebuggerTab::Occlusion, &RenderDebuggerPanel::drawOcclusionTab );
            drawTab( SW_LOCKEY( "EditorRenderDebug", "VisibleSceneTab" ), "renderDebugger.tab.visible", RenderDebuggerTab::VisibleScene, &RenderDebuggerPanel::drawVisibleSceneTab );
            drawTab( SW_LOCKEY( "EditorRenderDebug", "MaterialChangesTab" ), "renderDebugger.tab.materialChanges", RenderDebuggerTab::MaterialChanges, &RenderDebuggerPanel::drawMaterialChangesTab );
        }
    }

    // ------------------------------------------------------------------------------
    // 프레임 디버거
    // ------------------------------------------------------------------------------
    void RenderDebuggerPanel::drawFrameDebuggerTab()
    {
        const RenderDebuggerState& state    = *_pState;
        bool                       bEnabled = state._frameDebugger._bEnabled != SW_FALSE;
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EditorRenderDebug", "Enable" ), &bEnabled } ) )
            _viewModel.setFrameDebuggerEnabled( bEnabled );
        EditorAutomationTags::record( "renderDebugger.enable" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderDebug", "EnableTip" ) );
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bEnabled == false || state._listEvent.empty() );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorRenderDebug", "Previous" ) } ) )
                _viewModel.stepFrameDebugger( RenderDebuggerPanelInternal::kStepBackward );
            EditorAutomationTags::record( "renderDebugger.prev" );
            ImGui::SameLine();
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorRenderDebug", "Next" ) } ) )
                _viewModel.stepFrameDebugger( RenderDebuggerPanelInternal::kStepForward );
            EditorAutomationTags::record( "renderDebugger.next" );
        }
        ImGui::SameLine();
        if ( state._stopEvent.has_value() )
        {
            ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EditorRenderDebug", "StopAt",
                                                     TextArgumentList()
                                                         .addInteger( "event", static_cast<int64>( *state._stopEvent ) + 1 )
                                                         .addInteger( "eventCount", static_cast<int64>( state._listEvent.size() ) )
                                                         .addText( "pass", state._frameDebugger._stopPass.c_str() )
                                                         .addInteger( "draw", static_cast<int64>( state._frameDebugger._stopDraw ) ) )
                                        .c_str() );
        }
        else if ( bEnabled )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderDebug", "WholeFrame", TextArgumentList().addInteger( "eventCount", static_cast<int64>( state._listEvent.size() ) ) ).c_str() );
        }
        if ( bEnabled == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorRenderDebug", "FrameDebuggerHint" ) );
            return;
        }

        // 왼쪽: 기록(패스 실행 순서 · 패스 안 번호). 멈춤 뒤 기록은 흐리게 — 그리지 않았다.
        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##events", EditorSize{ EditorWidth::columns( RenderDebuggerPanelInternal::kEventListColumns ), EditorHeight::inherit() }, ImGuiChildFlags_Borders );
            EditorVirtualList       virtualList( static_cast<int32>( state._listEvent.size() ) ); // 장면 드로우는 수천 개다 — 보이는 줄만 그린다
            while ( virtualList.step() )
            {
                for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
                {
                    const uint32               index = static_cast<uint32>( row );
                    const FrameDebugDrawEvent& event = state._listEvent[index];
                    const ScopedEditorID       idScope( row );
                    const bool                 bStop         = state._stopEvent.has_value() && *state._stopEvent == index;
                    const ScopedEditorChrome   disabledScope = EditorChrome::beginDisabled( event._bSkipped != SW_FALSE );
                    if ( EditorWidgets::drawSelectable( { event._passName.c_str(), bStop || _selectedEvent.isSelected( row ) } ) )
                    {
                        _selectedEvent.select( row );
                        _viewModel.selectEvent( index );
                    }
                    EditorAutomationTags::recordFormat( "renderDebugger.event.%#", index );
                    ImGui::SameLine();
                    ImGui::TextDisabled( "#%u  %u idx  x%u", event._drawIndex, event._indexCount, event._groupCount );
                }
            }
        }
        ImGui::SameLine();

        // 오른쪽: 고른 드로우(없으면 멈춤 지점)의 PSO · 바인딩.
        const ScopedEditorChild childScope  = EditorWidgets::beginChild( "##eventDetail", EditorSize::inherit(), ImGuiChildFlags_Borders );
        const uint32            detailIndex = state._stopEvent.value_or( static_cast<uint32>( _selectedEvent.get() ) );
        if ( detailIndex < state._listEvent.size() )
            drawEventDetail( state._listEvent[detailIndex] );
    }

    void RenderDebuggerPanel::drawEventDetail( const FrameDebugDrawEvent& event )
    {
        ImGui::Text( "%s  #%u", event._passName.c_str(), event._drawIndex );
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderDebug", "DrawSummary",
                                                    TextArgumentList()
                                                        .addInteger( "pso", static_cast<int64>( event._pso ) )
                                                        .addInteger( "indexCount", static_cast<int64>( event._indexCount ) )
                                                        .addInteger( "groupCount", static_cast<int64>( event._groupCount ) )
                                                        .addInteger( "triangleCount", static_cast<int64>( event._triangleCount ) ) )
                                       .c_str() );
        ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderDebug", "TargetsHint" ) );
        ImGui::Separator();
        if ( event._pListBinding == nullptr || event._pListBinding->empty() )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderDebug", "NoBindings" ) );
            return;
        }
        for ( const string& binding : *event._pListBinding )
        {
            // 멤버 줄(들여 쓴 줄)은 흐리게 — 슬롯 줄이 눈에 먼저 들어오게.
            if ( binding.empty() == false && binding[0] == ' ' )
                ImGui::TextDisabled( "%s", binding.c_str() );
            else
                ImGui::TextUnformatted( binding.c_str() );
        }
    }

    // ------------------------------------------------------------------------------
    // 렌더 그래프
    // ------------------------------------------------------------------------------
    void RenderDebuggerPanel::drawRenderGraphTab()
    {
        const RenderDebuggerState& state = *_pState;
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorRenderDebug", "Capture" ) } ) )
            _viewModel.requestGraphCapture();
        EditorAutomationTags::record( "renderDebugger.capture" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderDebug", "CaptureTip" ) );
        for ( uint32 graphIndex = 0; graphIndex < static_cast<uint32>( state._listGraph.size() ); ++graphIndex )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawToggle( { EditorToggleType::Radio, state._listGraph[graphIndex]._graphName.c_str(), nullptr, state._graphIndex == graphIndex } ) )
                _viewModel.selectGraph( graphIndex );
            EditorAutomationTags::recordFormat( "renderDebugger.graph.%#", state._listGraph[graphIndex]._graphName );
        }
        if ( state._graphIndex >= state._listGraph.size() )
        {
            _drawnGraphNodeCount = 0;
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorRenderDebug", "NoGraph" ) );
            return;
        }
        const RenderGraphSnapshot& graph = state._listGraph[state._graphIndex];
        ImGui::SameLine();
        ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorRenderDebug", "GraphSummary",
                                                    TextArgumentList()
                                                        .addInteger( "passCount", static_cast<int64>( graph._listPass.size() ) )
                                                        .addInteger( "levelCount", static_cast<int64>( graph._levelCount ) )
                                                        .addInteger( "resourceCount", static_cast<int64>( graph._listResource.size() ) )
                                                        .addInteger( "transitionCount", static_cast<int64>( graph._transitionCount ) ) )
                                       .c_str() );
        drawGraphCanvas( graph );
    }

    void RenderDebuggerPanel::drawGraphCanvas( const RenderGraphSnapshot& graph )
    {
        const RenderDebuggerState&              state  = *_pState;
        const RenderDebuggerState::GraphLayout& layout = state._graphLayout;
        if ( _nodeGraph.beginCanvas( "RenderGraphCanvas", "", "renderDebugger.graph" ) == false )
            return;

        // 배치가 바뀌면(새 사본 · 다른 그래프) 노드를 다시 놓고 화면에 맞춘다. 사본은 읽기 전용이라 사람이 옮긴 자리는 다음 사본까지만 남는다.
        const bool bPlace = state._layoutSerial != _placedLayoutSerial;
        uint32     drawn  = 0;
        for ( const RenderDebuggerState::GraphLayout::Node& node : layout._listNode )
        {
            const RenderGraphSnapshot::Pass& pass = graph._listPass[node._pass];
            _nodeGraph.beginNode( RenderDebuggerState::GraphLayout::getNodeID( node._pass ) );
            // 이번 실행 계획에서 빠진 패스는 흐리게 쓰고 줄에 적는다(언리얼 RDG Insights 가 컬링된 패스를 가려 보이는 자리) — 선언한 접근의 선은 그대로 둔다
            const bool bSkipped = pass._bSkipped != SW_FALSE;
            if ( bSkipped )
                ImGui::TextDisabled( "%s", pass._name.c_str() );
            else
                ImGui::TextUnformatted( pass._name.c_str() );
            _nodeGraph.beginPin( RenderDebuggerState::GraphLayout::makeInputPinID( node._pass ), EditorPinType::Input );
            _nodeGraph.drawPinIcon( 0, true );
            _nodeGraph.endPin();
            ImGui::SameLine();
            const bool bAsync = pass._queue == RHIQueueType::AsyncCompute;
            if ( bSkipped )
                ImGui::TextDisabled( "L%u  skipped", pass._level );
            else if ( bAsync )
                ImGui::TextDisabled( "L%u  async", pass._level );
            else
                ImGui::TextDisabled( "L%u", pass._level );
            ImGui::SameLine();
            _nodeGraph.beginPin( RenderDebuggerState::GraphLayout::makeOutputPinID( node._pass ), EditorPinType::Output );
            _nodeGraph.drawPinIcon( 0, true );
            _nodeGraph.endPin();
            // 전이 수 · GPU 시간 겹쳐 보기(언리얼 RDG Insights 의 패스 줄) — 재지 않은 패스는 줄을 비운다.
            const bool bMeasured = node._pass < state._listPassMilliseconds.size() && state._listPassMilliseconds[node._pass] >= 0.0f;
            if ( bMeasured )
                ImGui::Text( "%u transitions  %.3f ms", pass._transitionCount, static_cast<float64>( state._listPassMilliseconds[node._pass] ) );
            else
                ImGui::Text( "%u transitions", pass._transitionCount );
            _nodeGraph.endNode();
            if ( bPlace )
                ed::SetNodePosition( EditorNodeGraphID::toNodeID( RenderDebuggerState::GraphLayout::getNodeID( node._pass ) ), ImVec2( node._position._x, node._position._y ) );
            ++drawn;
        }
        for ( uint32 linkIndex = 0; linkIndex < static_cast<uint32>( layout._listLink.size() ); ++linkIndex )
        {
            const RenderDebuggerState::GraphLayout::Link& link = layout._listLink[linkIndex];
            ed::Link( EditorNodeGraphID::toLinkID( RenderDebuggerState::GraphLayout::makeLinkID( linkIndex ) ), EditorNodeGraphID::toPinID( RenderDebuggerState::GraphLayout::makeOutputPinID( link._fromPass ) ),
                      EditorNodeGraphID::toPinID( RenderDebuggerState::GraphLayout::makeInputPinID( link._toPass ) ) );
        }
        if ( bPlace )
        {
            _placedLayoutSerial = state._layoutSerial;
            _nodeGraph.requestContentFit();
        }
        _drawnGraphNodeCount = drawn;
        _nodeGraph.finishCanvas( drawn );
    }

    // ------------------------------------------------------------------------------
    // 버퍼
    // ------------------------------------------------------------------------------
    void RenderDebuggerPanel::drawBuffersTab()
    {
        const RenderDebuggerState& state = *_pState;
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorRenderDebug", "RefreshList" ) } ) )
            _viewModel.requestBufferList();
        EditorAutomationTags::record( "renderDebugger.bufferList" );
        ImGui::SameLine();
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( state._selectedBuffer.has_value() == false );
            if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorRenderDebug", "ReadBuffer" ) } ) )
                _viewModel.refreshBuffer();
            EditorAutomationTags::record( "renderDebugger.readBuffer" );
        }
        for ( const BufferViewScalar scalar : EnumRange<BufferViewScalar>{} )
        {
            ImGui::SameLine();
            if ( EditorWidgets::drawToggle( { EditorToggleType::Radio, EnumNameCache::getEnumText( scalar ), nullptr, state._bufferLayout._scalar == scalar } ) )
                _viewModel.setBufferScalar( scalar );
        }
        if ( state._listBuffer.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorRenderDebug", "NoBuffers" ) );
            return;
        }

        {
            const ScopedEditorChild childScope = EditorWidgets::beginChild( "##buffers", EditorSize{ EditorWidth::columns( RenderDebuggerPanelInternal::kBufferListColumns ), EditorHeight::inherit() }, ImGuiChildFlags_Borders );
            for ( uint32 index = 0; index < static_cast<uint32>( state._listBuffer.size() ); ++index )
            {
                const RenderBufferEntry& entry = state._listBuffer[index];
                const ScopedEditorID     idScope( static_cast<int32>( index ) );
                if ( EditorWidgets::drawSelectable( { entry._name.c_str(), state._selectedBuffer == optional<uint32>{ index } } ) )
                    _viewModel.selectBuffer( index );
                EditorAutomationTags::recordFormat( "renderDebugger.buffer.%#.%#", entry._name, entry._slot ); // 이름으로 고른다 — 차례는 렌더 경로가 정한다
                ImGui::SameLine();
                ImGui::TextDisabled( "[%u]  %u x %u B", entry._slot, entry._elementCount, entry._elementSize );
            }
        }
        ImGui::SameLine();

        const ScopedEditorChild                      childScope = EditorWidgets::beginChild( "##bufferContent", EditorSize::inherit(), ImGuiChildFlags_Borders );
        const RenderDebuggerState::BufferViewLayout& layout     = state._bufferLayout;
        const uint32                                 rowCount   = layout.getRowCount( state._bufferContent._bytes.size() );
        if ( state._bBufferReading != SW_FALSE )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderDebug", "ReadingBuffer" ) );
        else if ( state._selectedBuffer.has_value() && rowCount == 0 )
            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorRenderDebug", "BufferNotRead" ) );
        // 번호 열 + 4 바이트 칸 — 숫자는 오른쪽 맞춤(표 규칙).
        if ( rowCount > 0 )
        {
            // 열 목록은 줄이 있는 프레임에만 만든다(헤더에 EditorWidgets::TableColumn 을 끌어오지 않으려 지역으로 둔다 — 열 수는 많아야 5 개다).
            vector<EditorWidgets::TableColumn> listTableColumn;
            listTableColumn.reserve( layout._columnCount + 1 );
            listTableColumn.push_back( EditorWidgets::TableColumn{ "#" } );
            for ( uint32 column = 0; column < layout._columnCount; ++column )
            {
                listTableColumn.push_back( EditorWidgets::TableColumn{ layout._listColumnName[column].c_str() } );
            }
            if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##bufferRows", listTableColumn, RenderDebuggerPanelInternal::kTableFlags, EditorSize::inherit() ) )
            {
                EditorVirtualList virtualList( static_cast<int32>( rowCount ) );
                while ( virtualList.step() )
                {
                    for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
                    {
                        if ( layout.formatRow( state._bufferContent._bytes, static_cast<uint32>( row ), _listBufferCell ) == false )
                            continue;
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextDisabled( "%d", row );
                        for ( const string& cell : _listBufferCell )
                        {
                            ImGui::TableNextColumn();
                            EditorChrome::alignNextRight( ImGui::CalcTextSize( cell.c_str() ).x );
                            ImGui::TextUnformatted( cell.c_str() );
                        }
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------------------
    // 가림 · 스트리밍
    // ------------------------------------------------------------------------------
    void RenderDebuggerPanel::drawOcclusionTab()
    {
        const RenderDebuggerState& state = *_pState;
        using Internal                   = RenderDebuggerPanelInternal;

        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EditorRenderDebug", "StreamingHeader" ) );
        const TextureStreamingCounters& streaming = state._streaming;
        ImGui::Text( "%s", SW_LOCKEYFORMAT( "EditorRenderDebug", "StreamingSummary",
                                            TextArgumentList()
                                                .addInteger( "textureCount", static_cast<int64>( streaming._textureCount ) )
                                                .addInteger( "belowWantedCount", static_cast<int64>( streaming._belowWantedCount ) )
                                                .addInteger( "missingMipCount", static_cast<int64>( streaming._missingMipCount ) )
                                                .addInteger( "uploadsWaiting", static_cast<int64>( streaming._uploadsWaiting ) ) )
                               .c_str() );
        ImGui::TextDisabled( "resident %s  pool %s  in flight %s", StringUtil::formatByteSize( streaming._residentBytes ).c_str(), StringUtil::formatByteSize( streaming._poolBytes ).c_str(),
                             StringUtil::formatByteSize( streaming._bytesInFlight ).c_str() );

        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EditorRenderDebug", "OcclusionHeader" ) );
        // 주 시점 GPU 컬링 — 몇 프레임 늦게 되읽은 배치마다의 그린 수(PassVisibilityReadback). 후보와 그린 수의 차이가 절두체 밖 · 가림 · LOD 로 빠진 인스턴스다.
        const RenderCullStats& cull = state._cull;
        if ( cull._bValid != SW_FALSE )
        {
            ImGui::TextDisabled( "GPU cull  drawn %u / %u instances  culled %u  batches %u", cull._visibleInstances, cull._candidateInstances,
                                 cull._candidateInstances > cull._visibleInstances ? cull._candidateInstances - cull._visibleInstances : 0u, cull._batchCount );
        }
        // 빠진 수를 가른 값 — 창이 그려지는 동안만 컬링이 센다(RenderDebuggerViewModel::findEditorSources 가 요청한다).
        if ( cull._bValid != SW_FALSE && cull._bCullReasonsValid != SW_FALSE )
            ImGui::TextDisabled( "Culled by frustum %u  by occlusion %u", cull._frustumCulled, cull._occluded );
        const shared_ptr<const OcclusionTileSnapshot>& pSnapshot = state._pOcclusion;
        if ( pSnapshot == nullptr || pSnapshot->isValid() == false )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorRenderDebug", "NoOcclusion" ) );
            return;
        }
        const OcclusionTileStats& stats = state._occlusion;
        ImGui::Text( "%s", SW_LOCKEYFORMAT( "EditorRenderDebug", "OcclusionSummary",
                                            TextArgumentList()
                                                .addInteger( "columns", static_cast<int64>( pSnapshot->_columns ) )
                                                .addInteger( "rows", static_cast<int64>( pSnapshot->_rows ) )
                                                .addInteger( "coveredCount", static_cast<int64>( stats._coveredTileCount ) )
                                                .addInteger( "tileCount", static_cast<int64>( stats._tileCount ) )
                                                .addDecimal( "nearestDepth", static_cast<float64>( stats._nearestDepth ), Internal::kDepthDecimals ) )
                               .c_str() );

        // 타일 격자(HZB 16 px 밉의 최대 깊이) — 가까울수록 어둡고, 아무것도 없는 타일(깊이 1)은 바탕 그대로다. 그 뒤의 물체는 GPU 컬링이 거른다.
        const ImVec2  available = ImGui::GetContentRegionAvail();
        const float32 cell      = MathUtil::min( Internal::kTileCellMax, MathUtil::min( available.x / static_cast<float32>( pSnapshot->_columns ), available.y / static_cast<float32>( pSnapshot->_rows ) ) );
        if ( cell <= 0.0f )
            return;
        const ImVec2 origin    = ImGui::GetCursorScreenPos();
        ImDrawList*  pDrawList = ImGui::GetWindowDrawList();
        for ( uint32 row = 0; row < pSnapshot->_rows; ++row )
        {
            for ( uint32 column = 0; column < pSnapshot->_columns; ++column )
            {
                const float32 depth = pSnapshot->_listTileDepth[static_cast<size_t>( row ) * pSnapshot->_columns + column];
                if ( depth >= 1.0f )
                    continue;
                const float32 shade = MathUtil::saturate( depth );
                const ImVec2  cellMin{ origin.x + static_cast<float32>( column ) * cell, origin.y + static_cast<float32>( row ) * cell };
                pDrawList->AddRectFilled( cellMin, ImVec2{ cellMin.x + cell, cellMin.y + cell }, ImGui::GetColorU32( ImVec4{ shade, shade, shade, 1.0f } ) );
            }
        }
        EditorWidgets::dummy( EditorSize::measured( cell * static_cast<float32>( pSnapshot->_columns ), cell * static_cast<float32>( pSnapshot->_rows ) ) );
        EditorAutomationTags::record( "renderDebugger.occlusionTiles" );
    }

    // ------------------------------------------------------------------------------
    // 보이는 것 — 시점마다 컬링 수, 주 시점이 낸 메시 · 머티리얼
    // ------------------------------------------------------------------------------
    void RenderDebuggerPanel::drawVisibleSceneTab()
    {
        const RenderDebuggerState& state      = *_pState;
        const auto                 drawNumber = []( uint64 value )
        {
            StringBuilder<constant::buffer::kMax32> text;
            text.appendFormat( "%#", value );
            ImGui::TableNextColumn();
            EditorChrome::alignNextRight( ImGui::CalcTextSize( text.c_str() ).x );
            ImGui::TextUnformatted( text.c_str() );
        };

        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EditorRenderDebug", "CullViewsHeader" ) );
        if ( state._listCullView.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorRenderDebug", "NoCullViews" ) );
        }
        else if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##cullViews",
                                                                                   { { SW_LOCKEY( "EditorRenderDebug", "ColumnView" ) },
                                                                                     { SW_LOCKEY( "EditorRenderDebug", "ColumnDrawn" ) },
                                                                                     { SW_LOCKEY( "EditorRenderDebug", "ColumnFrustum" ) },
                                                                                     { SW_LOCKEY( "EditorRenderDebug", "ColumnOccluded" ) } },
                                                                                   ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit ) )
        {
            for ( const RenderViewCullStats& view : state._listCullView )
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text( "%s %u", EnumNameCache::getEnumName( view._type ), view._index );
                drawNumber( view._visibleInstances );
                drawNumber( view._frustumCulled );
                drawNumber( view._occluded );
            }
        }

        EditorWidgets::drawSectionHeader( SW_LOCKEY( "EditorRenderDebug", "VisibleBatchesHeader" ) );
        const vector<RenderBatchStats>& listMesh     = state._stats._listMesh;
        const vector<RenderBatchStats>& listMaterial = state._stats._listMaterial;
        if ( listMesh.empty() && listMaterial.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorRenderDebug", "NoVisibleBatches" ) );
            return;
        }
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##visibleBatches",
                                                                              { { SW_LOCKEY( "EditorRenderDebug", "ColumnType" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnTriangles" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnBatches" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnName" ) } },
                                                                              RenderDebuggerPanelInternal::kTableFlags ) )
        {
            const int32       meshCount = static_cast<int32>( listMesh.size() ); // 메시 줄 다음에 머티리얼 줄
            EditorVirtualList virtualList( meshCount + static_cast<int32>( listMaterial.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
                {
                    const bool              bMesh = row < meshCount;
                    const RenderBatchStats& batch = bMesh ? listMesh[static_cast<size_t>( row )] : listMaterial[static_cast<size_t>( row - meshCount )];
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextDisabled( "%s", bMesh ? SW_LOCKEY( "EditorRenderDebug", "TypeMesh" ) : SW_LOCKEY( "EditorRenderDebug", "TypeMaterial" ) );
                    drawNumber( batch._triangleCount );
                    drawNumber( batch._batchCount );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( batch._name.c_str() );
                }
            }
        }
    }

    // ------------------------------------------------------------------------------
    // 머티리얼 변경 — 누가 · 앞 값 → 새 값
    // ------------------------------------------------------------------------------
    void RenderDebuggerPanel::drawMaterialChangesTab()
    {
        const RenderDebuggerState& state      = *_pState;
        bool                       bRecording = state._bMaterialRecording != SW_FALSE;
        if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, SW_LOCKEY( "EditorRenderDebug", "RecordMaterialChanges" ), &bRecording } ) )
            _viewModel.setMaterialRecording( bRecording );
        EditorAutomationTags::record( "renderDebugger.recordMaterialChanges" );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EditorRenderDebug", "RecordMaterialChangesTip" ) );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EditorRenderDebug", "ClearMaterialChanges" ) } ) )
            _viewModel.clearMaterialChanges();
        if ( state._listMaterialChange.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorRenderDebug", "NoMaterialChanges" ) );
            return;
        }
        if ( const ScopedEditorTable table = EditorWidgets::beginHeaderTable( "##materialChanges",
                                                                              { { SW_LOCKEY( "EditorRenderDebug", "ColumnType" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnTarget" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnPrevious" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnCurrent" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnCount" ) },
                                                                                { SW_LOCKEY( "EditorRenderDebug", "ColumnCaller" ) } },
                                                                              RenderDebuggerPanelInternal::kTableFlags ) )
        {
            EditorVirtualList virtualList( static_cast<int32>( state._listMaterialChange.size() ) );
            while ( virtualList.step() )
            {
                for ( int32 row = virtualList.getBegin(); row < virtualList.getEnd(); ++row )
                {
                    const RenderDebuggerState::MaterialChangeRow& change = state._listMaterialChange[static_cast<size_t>( row )];
                    ImGui::TableNextRow();
                    for ( const utf8* pText : { change._pTypeName, change._target.c_str(), change._previous.c_str(), change._current.c_str() } )
                    {
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted( pText );
                    }
                    ImGui::TableNextColumn();
                    ImGui::Text( "%u", change._count );
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted( change._caller.c_str() );
                }
            }
        }
    }
} // namespace sw::editor
